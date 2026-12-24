/*
 * salvor-engine — drive facts on Linux, from sysfs and /proc/self/mountinfo.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/sysmacros.h>
#include <linux/blkpg.h>
#include <linux/fs.h>
#include "platform.h"
#include "reread.h"

const char *platform_name(void)
{
  return "linux";
}

int platform_is_admin(void)
{
  return geteuid() == 0;
}

static int read_text(const char *path, char *buf, size_t size)
{
  FILE *f = fopen(path, "r");
  size_t n;
  if(f == NULL)
    return -1;
  n = fread(buf, 1, size - 1, f);
  fclose(f);
  buf[n] = '\0';
  while(n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' ' || buf[n - 1] == '\t'))
    buf[--n] = '\0';
  return 0;
}

static int read_flag(const char *name, const char *attr)
{
  char path[PATH_MAX];
  char buf[64];
  snprintf(path, sizeof(path), "/sys/block/%s/%s", name, attr);
  if(read_text(path, buf, sizeof(buf)) < 0 || buf[0] == '\0')
    return -1;
  return strtoull(buf, NULL, 10) > 0 ? 1 : 0;
}

/* "/dev/sda" or a /dev/disk/by-* link → "sda", when it is a whole disk. */
static int whole_disk_name(const char *device, char *name, size_t size)
{
  char real[PATH_MAX];
  char path[PATH_MAX];
  size_t len;
  if(realpath(device, real) == NULL || strncmp(real, "/dev/", 5) != 0)
    return -1;
  len = strlen(real + 5);
  if(len >= size)
    return -1;
  memcpy(name, real + 5, len + 1);
  snprintf(path, sizeof(path), "/sys/block/%s", name);
  return access(path, F_OK) == 0 ? 0 : -1;
}

static void bus_of(const char *name, char *bus, size_t size)
{
  char path[PATH_MAX];
  char real[PATH_MAX];
  const char *found = "unknown";
  snprintf(path, sizeof(path), "/sys/block/%s", name);
  if(realpath(path, real) != NULL)
  {
    /* USB first: a USB enclosure's path also passes through a SCSI host. */
    if(strstr(real, "/usb") != NULL)
      found = "usb";
    else if(strstr(real, "/nvme") != NULL)
      found = "nvme";
    else if(strstr(real, "/mmc") != NULL)
      found = "sd";
    else if(strstr(real, "/ata") != NULL)
      found = "sata";
    else if(strstr(real, "/virtio") != NULL)
      found = "virtio";
    else if(strncmp(name, "loop", 4) == 0)
      found = "loop";
    else if(strncmp(name, "nbd", 3) == 0)
      found = "nbd";
    else if(strncmp(name, "md", 2) == 0)
      found = "raid";
    else if(strstr(real, "/host") != NULL)
      found = "scsi";
  }
  snprintf(bus, size, "%s", found);
}

/* Does block device `block` (sda1, dm-0, md127…) live on whole disk `disk`? */
static int block_on_disk(const char *block, const char *disk, int depth)
{
  char path[PATH_MAX];
  char real[PATH_MAX];
  DIR *dir;
  const struct dirent *entry;
  int found = 0;
  if(depth > 8)
    return 0;
  if(strcmp(block, disk) == 0)
    return 1;
  snprintf(path, sizeof(path), "/sys/class/block/%s/partition", block);
  if(access(path, F_OK) == 0)
  {
    /* A partition's sysfs folder sits inside its disk's folder. */
    char *slash;
    snprintf(path, sizeof(path), "/sys/class/block/%s", block);
    if(realpath(path, real) == NULL || (slash = strrchr(real, '/')) == NULL)
      return 0;
    *slash = '\0';
    slash = strrchr(real, '/');
    return slash != NULL && strcmp(slash + 1, disk) == 0;
  }
  /* Device mapper (LVM, LUKS) and md RAID: follow the devices underneath. */
  snprintf(path, sizeof(path), "/sys/class/block/%s/slaves", block);
  dir = opendir(path);
  if(dir == NULL)
    return 0;
  while(!found && (entry = readdir(dir)) != NULL)
  {
    if(entry->d_name[0] != '.')
      found = block_on_disk(entry->d_name, disk, depth + 1);
  }
  closedir(dir);
  return found;
}

/* mountinfo escapes spaces and a few other characters as \ooo. */
static void unescape_octal(char *s)
{
  char *out = s;
  for(; *s != '\0'; s++)
  {
    if(s[0] == '\\' && s[1] >= '0' && s[1] <= '7' && s[2] >= '0' && s[2] <= '7' &&
        s[3] >= '0' && s[3] <= '7')
    {
      *out++ = (char)(((s[1] - '0') << 6) | ((s[2] - '0') << 3) | (s[3] - '0'));
      s += 3;
    }
    else
      *out++ = *s;
  }
  *out = '\0';
}

/* True when the disk holds a filesystem the running system writes to. Uses the
   mount source rather than the device number, which btrfs doesn't report. */
static int holds_running_system(const char *disk)
{
  static const char *const system_mounts[] = {
    "/", "/boot", "/boot/efi", "/efi", "/home", "/usr", "/var", NULL
  };
  FILE *f = fopen("/proc/self/mountinfo", "r");
  char line[8192];
  int found = 0;
  if(f == NULL)
    return 0;
  while(!found && fgets(line, sizeof(line), f) != NULL)
  {
    char mountpoint[PATH_MAX];
    char source[PATH_MAX];
    char real[PATH_MAX];
    const char *sep = strstr(line, " - ");
    unsigned int i;
    int wanted = 0;
    if(sep == NULL || sscanf(line, "%*s %*s %*s %*s %4095s", mountpoint) != 1 ||
        sscanf(sep + 3, "%*s %4095s", source) != 1)
      continue;
    unescape_octal(mountpoint);
    unescape_octal(source);
    for(i = 0; system_mounts[i] != NULL; i++)
      if(strcmp(mountpoint, system_mounts[i]) == 0)
        wanted = 1;
    if(!wanted || strncmp(source, "/dev/", 5) != 0 || realpath(source, real) == NULL ||
        strncmp(real, "/dev/", 5) != 0)
      continue;
    found = block_on_disk(real + 5, disk, 0);
  }
  fclose(f);
  return found;
}

void platform_device_extra(const char *device, device_extra_t *extra)
{
  char name[256];
  char path[PATH_MAX];
  char discard[64];
  struct stat st;
  memset(extra, 0, sizeof(*extra));
  extra->removable = extra->rotational = extra->trim = extra->read_only = -1;
  snprintf(extra->bus, sizeof(extra->bus), "unknown");
  if(stat(device, &st) == 0 && S_ISREG(st.st_mode))
  {
    snprintf(extra->bus, sizeof(extra->bus), "image");
    extra->removable = extra->rotational = extra->trim = 0;
    extra->read_only = access(device, W_OK) == 0 ? 0 : 1;
    return;
  }
  if(whole_disk_name(device, name, sizeof(name)) < 0)
    return;
  bus_of(name, extra->bus, sizeof(extra->bus));
  extra->removable = read_flag(name, "removable");
  extra->read_only = read_flag(name, "ro");
  extra->rotational = read_flag(name, "queue/rotational");
  snprintf(path, sizeof(path), "/sys/block/%s/queue/discard_max_bytes", name);
  if(read_text(path, discard, sizeof(discard)) == 0 && discard[0] != '\0')
    extra->trim = strtoull(discard, NULL, 10) > 0 ? 1 : 0;
  snprintf(path, sizeof(path), "/sys/block/%s/device/firmware_rev", name);
  if(read_text(path, extra->firmware, sizeof(extra->firmware)) < 0)
  {
    snprintf(path, sizeof(path), "/sys/block/%s/device/rev", name);
    if(read_text(path, extra->firmware, sizeof(extra->firmware)) < 0)
      extra->firmware[0] = '\0';
  }
  snprintf(path, sizeof(path), "/sys/block/%s/device/model", name);
  if(read_text(path, extra->model, sizeof(extra->model)) < 0)
    extra->model[0] = '\0';
  extra->system = holds_running_system(name);
}

int platform_create_file(const char *path)
{
  return open(path, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
}

int platform_remove_file(const char *path)
{
  return unlink(path);
}

int platform_make_folder(const char *path)
{
  return mkdir(path, 0755);
}

int platform_remove_folder(const char *path)
{
  return rmdir(path);
}

int platform_move_over(const char *from, const char *to)
{
  return rename(from, to);
}

int platform_set_file_time(int fd, time_t when)
{
  const struct timespec times[2] = { { when, 0 }, { when, 0 } };
  return futimens(fd, times);
}

int platform_is_folder(const char *path)
{
  struct stat st;
  return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int platform_is_file(const char *path)
{
  struct stat st;
  return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

FILE *platform_open_to_read(const char *path)
{
  return fopen(path, "rb");
}

FILE *platform_open_to_write(const char *path)
{
  return fopen(path, "wb");
}

FILE *platform_open_to_append(const char *path)
{
  return fopen(path, "ab");
}

/* ---- Writing to a drive or image (commit and undo) ---------------------------------- */

struct platform_device
{
  int fd;
  int block;  /* a block device rather than an image file */
  uint64_t size;
};

platform_device_t *platform_device_open(const char *path, int *busy, char *error, size_t size)
{
  platform_device_t *d;
  struct stat st;
  /* O_EXCL without O_CREAT claims a block device for this process alone (it fails
     with EBUSY while anything holds it) and means nothing for a file. Unlike
     TestDisk's own open, there is no second try without it. */
  const int fd = open(path, O_RDWR | O_EXCL | O_CLOEXEC);
  *busy = 0;
  if(fd < 0)
  {
    const int e = errno;
    if(e == EBUSY)
    {
      *busy = 1;
      snprintf(error, size, "%s is in use: a partition on it is mounted, or the system uses it "
          "(swap, RAID, LVM or an encrypted volume). Unmount it and try again.", path);
    }
    else if(e == EROFS || (e == EACCES && geteuid() == 0))
      snprintf(error, size, "%s is read-only: it may be write-protected.", path);
    else if(e == EACCES || e == EPERM)
      snprintf(error, size, "Salvor needs admin access to write to %s.", path);
    else
      snprintf(error, size, "Salvor couldn't open %s to write: %s", path, strerror(e));
    return NULL;
  }
  if(fstat(fd, &st) != 0 || !(S_ISBLK(st.st_mode) || S_ISREG(st.st_mode)))
  {
    snprintf(error, size, "%s isn't a drive or a disk image.", path);
    close(fd);
    return NULL;
  }
  /* An image: no one else may write to it while this does (Salvor's other writes,
     or any program that locks it the same way). */
  if(S_ISREG(st.st_mode) && flock(fd, LOCK_EX | LOCK_NB) != 0)
  {
    const int e = errno;
    *busy = e == EWOULDBLOCK;
    snprintf(error, size, e == EWOULDBLOCK ? "%s is open in another program that is writing to it." :
        "Salvor couldn't lock %s: %s", path, strerror(e));
    close(fd);
    return NULL;
  }
  d = calloc(1, sizeof(*d));
  if(d == NULL)
  {
    snprintf(error, size, "Out of memory.");
    close(fd);
    return NULL;
  }
  d->fd = fd;
  d->block = S_ISBLK(st.st_mode);
  d->size = (uint64_t)st.st_size;
  if(d->block && ioctl(fd, BLKGETSIZE64, &d->size) != 0)
  {
    snprintf(error, size, "Salvor couldn't find the size of %s: %s", path, strerror(errno));
    platform_device_close(d);
    return NULL;
  }
  return d;
}

uint64_t platform_device_size(const platform_device_t *d)
{
  return d->size;
}

int platform_device_read(platform_device_t *d, void *buf, size_t size, uint64_t offset)
{
  unsigned char *p = buf;
  while(size > 0)
  {
    const ssize_t n = pread(d->fd, p, size, (off_t)offset);
    if(n < 0 && errno == EINTR)
      continue;
    if(n <= 0)
    {
      if(n == 0)
        errno = EIO;
      return -1;
    }
    p += n;
    size -= (size_t)n;
    offset += (uint64_t)n;
  }
  return 0;
}

int platform_device_write(platform_device_t *d, const void *buf, size_t size, uint64_t offset)
{
  const unsigned char *p = buf;
  while(size > 0)
  {
    const ssize_t n = pwrite(d->fd, p, size, (off_t)offset);
    if(n < 0 && errno == EINTR)
      continue;
    if(n <= 0)
    {
      if(n == 0)
        errno = ENOSPC;
      return -1;
    }
    p += n;
    size -= (size_t)n;
    offset += (uint64_t)n;
  }
  return 0;
}

int platform_device_sync(platform_device_t *d)
{
  if(fsync(d->fd) != 0)
    return -1;
  /* The kernel's copy of the drive's blocks goes, so reading back checks the drive. */
  if(d->block)
    (void)ioctl(d->fd, BLKFLSBUF, 0);
  else
    (void)posix_fadvise(d->fd, 0, 0, POSIX_FADV_DONTNEED);
  return 0;
}

const char *platform_device_error(platform_device_t *d, int e)
{
  (void)d;
  return strerror(e);
}

/* "1", "1 and 3", "1, 3 and 5" into out. */
/* The partitions kept in their old place, named as the system names them (the drive's
   name from sysfs: sdb1), or by number if that can't be read; and "sdb1, sdb2 and sdb5"
   for the message. */
static void name_kept(const char *dir, const unsigned *numbers, const size_t n, platform_kept_t *kept,
    const size_t max, size_t *nkept, char *out, const size_t size)
{
  char real[PATH_MAX];
  const char *disk = NULL;
  size_t i;
  if(realpath(dir, real) != NULL && strrchr(real, '/') != NULL)
    disk = strrchr(real, '/') + 1;
  out[0] = '\0';
  for(i = 0; i < n; i++)
  {
    char name[sizeof(kept[0].name)];
    char one[sizeof(name) + 8];
    if(disk != NULL && disk[0] != '\0')
      layout_partition_name(disk, numbers[i], name, sizeof(name));
    else
      snprintf(name, sizeof(name), "%u", numbers[i]);
    if(kept != NULL && *nkept < max)
    {
      kept[*nkept].number = numbers[i];
      snprintf(kept[*nkept].name, sizeof(kept[*nkept].name), "%s", name);
      (*nkept)++;
    }
    snprintf(one, sizeof(one), "%s%s", i == 0 ? "" : i + 1 == n ? " and " : ", ", name);
    strncat(out, one, size - strlen(out) - 1);
  }
}

/* What BLKRRPART does in one go, a partition at a time (as `partx -u`): the steps
   from what sysfs says the system has to the new layout. Steps on a partition that is
   in use fail; the others still happen. */
static int reread_by_partition(platform_device_t *d, const layout_t *layout, platform_kept_t *kept,
    const size_t max, size_t *nkept, char *error, size_t size)
{
  struct stat st;
  char dir[64];
  layout_t have;
  reread_step_t *steps;
  unsigned failed[LAYOUT_MAX];
  size_t nfailed = 0;
  size_t worked = 0;
  size_t n, i;
  int sector = 512;
  int last_errno = 0;
  if(fstat(d->fd, &st) != 0)
    return -1;
  snprintf(dir, sizeof(dir), "/sys/dev/block/%u:%u", major(st.st_rdev), minor(st.st_rdev));
  if(layout_from_sysfs(dir, &have) < 0)
  {
    snprintf(error, size, "The system is still using a partition on this drive, and Salvor couldn't read "
        "which partitions it knows (%s), so it keeps the old partition list until it restarts or the "
        "drive is plugged in again.", dir);
    return -1;
  }
  (void)ioctl(d->fd, BLKSSZGET, &sector);
  steps = calloc(2 * (have.n + layout->n) + 1, sizeof(*steps));
  if(steps == NULL)
  {
    layout_free(&have);
    snprintf(error, size, "Out of memory.");
    return -1;
  }
  n = reread_plan(&have, layout, sector > 0 ? (unsigned)sector : 512, steps);
  for(i = 0; i < n; i++)
  {
    struct blkpg_partition part;
    struct blkpg_ioctl_arg arg;
    size_t j;
    int seen = 0;
    memset(&part, 0, sizeof(part));
    memset(&arg, 0, sizeof(arg));
    part.pno = (int)steps[i].number;
    part.start = (long long)steps[i].start;
    part.length = (long long)steps[i].size;
    arg.op = steps[i].kind == REREAD_DELETE ? BLKPG_DEL_PARTITION
           : steps[i].kind == REREAD_RESIZE ? BLKPG_RESIZE_PARTITION : BLKPG_ADD_PARTITION;
    arg.datalen = sizeof(part);
    arg.data = &part;
    if(ioctl(d->fd, BLKPG, &arg) == 0)
    {
      worked++;
      continue;
    }
    last_errno = errno;
    for(j = 0; j < nfailed; j++)
      seen = seen || failed[j] == steps[i].number;
    if(!seen && nfailed < LAYOUT_MAX)
      failed[nfailed++] = steps[i].number;
  }
  free(steps);
  layout_free(&have);
  if(nfailed == 0)
    return 1;
  {
    char numbers[400];
    name_kept(dir, failed, nfailed, kept, max, nkept, numbers, sizeof(numbers));
    snprintf(error, size, nfailed == 1 ?
        "The system knows the new table except partition %s: something is using it (%s), so the system "
        "keeps its old place until it restarts or the drive is plugged in again." :
        "The system knows the new table except partitions %s: something is using them (%s), so the "
        "system keeps their old places until it restarts or the drive is plugged in again.",
        numbers, strerror(last_errno));
  }
  /* Partly: some step worked. A partition that moves takes two steps (delete, add);
     when it is in use both fail, so failures are counted by partition, not by step. */
  return worked > 0 ? 2 : -1;
}

int platform_device_reread(platform_device_t *d, const layout_t *layout, platform_kept_t *kept,
    const size_t max, size_t *nkept, char *error, size_t size)
{
  int tries;
  if(!d->block)
    return 0;
  /* Right after a write, udev may still be looking at the old partitions: a busy
     answer is tried again for a second before going one partition at a time. */
  for(tries = 0; ; tries++)
  {
    if(ioctl(d->fd, BLKRRPART) == 0)
      return 1;
    if(errno != EBUSY || tries >= 4)
      break;
    usleep(250000);
  }
  /* A partition, or a drive the kernel doesn't partition (a loop device without
     partition scanning): nothing to re-read. */
  if(errno == EINVAL)
    return 0;
  if(errno == EBUSY && layout != NULL)
    return reread_by_partition(d, layout, kept, max, nkept, error, size);
  snprintf(error, size, errno == EBUSY ?
      "The system is still using a partition on this drive, so it keeps the old partition list "
      "until it restarts or the drive is plugged in again." :
      "The system couldn't read the new partition table: %s", strerror(errno));
  return -1;
}

void platform_device_close(platform_device_t *d)
{
  if(d == NULL)
    return;
  close(d->fd);
  free(d);
}
