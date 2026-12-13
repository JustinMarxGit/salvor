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
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "platform.h"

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
