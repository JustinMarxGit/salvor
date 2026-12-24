/*
 * salvor-engine — drive facts on Windows, from storage IOCTLs.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utime.h>
#include <windows.h>
#include <winioctl.h>
#include "platform.h"

const char *platform_name(void)
{
  return "windows";
}

int platform_is_admin(void)
{
  HANDLE token;
  TOKEN_ELEVATION elevation;
  DWORD size = 0;
  int admin = 0;
  if(!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    return 0;
  if(GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size))
    admin = elevation.TokenIsElevated != 0;
  CloseHandle(token);
  return admin;
}

static int query_property(HANDLE h, STORAGE_PROPERTY_ID id, void *out, DWORD size)
{
  STORAGE_PROPERTY_QUERY query;
  DWORD returned = 0;
  memset(&query, 0, sizeof(query));
  query.PropertyId = id;
  query.QueryType = PropertyStandardQuery;
  return DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), out, size,
      &returned, NULL) ? 0 : -1;
}

static const char *bus_name(STORAGE_BUS_TYPE bus)
{
  switch(bus)
  {
    case BusTypeAta:
    case BusTypeSata:
      return "sata";
    case BusTypeNvme:
      return "nvme";
    case BusTypeUsb:
      return "usb";
    case BusTypeSd:
    case BusTypeMmc:
      return "sd";
    case BusTypeScsi:
    case BusTypeiScsi:
      return "scsi";
    case BusTypeSas:
      return "sas";
    case BusTypeRAID:
    case BusTypeSpaces:
      return "raid";
    case BusTypeVirtual:
    case BusTypeFileBackedVirtual:
      return "virtual";
    default:
      return "unknown";
  }
}

/* Physical drive numbers that hold the running Windows installation. */
static int system_disk_number(void)
{
  char windir[MAX_PATH];
  char volume[8];
  HANDLE h;
  BYTE buffer[sizeof(VOLUME_DISK_EXTENTS) + 8 * sizeof(DISK_EXTENT)];
  VOLUME_DISK_EXTENTS *extents = (VOLUME_DISK_EXTENTS *)buffer;
  DWORD returned = 0;
  int number = -1;
  if(GetSystemWindowsDirectoryA(windir, sizeof(windir)) < 2 || windir[1] != ':')
    return -1;
  snprintf(volume, sizeof(volume), "\\\\.\\%c:", windir[0]);
  h = CreateFileA(volume, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
  if(h == INVALID_HANDLE_VALUE)
    return -1;
  if(DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, buffer, sizeof(buffer),
        &returned, NULL) && extents->NumberOfDiskExtents > 0)
    number = (int)extents->Extents[0].DiskNumber;
  CloseHandle(h);
  return number;
}

static char system_drive_letter(void)
{
  char windir[MAX_PATH];
  if(GetSystemWindowsDirectoryA(windir, sizeof(windir)) < 2 || windir[1] != ':')
    return 0;
  return windir[0];
}

void platform_device_extra(const char *device, device_extra_t *extra)
{
  static const char physical[] = "\\\\.\\PhysicalDrive";
  BYTE buffer[1024];
  STORAGE_DEVICE_DESCRIPTOR *descriptor = (STORAGE_DEVICE_DESCRIPTOR *)buffer;
  DEVICE_TRIM_DESCRIPTOR trim;
  DEVICE_SEEK_PENALTY_DESCRIPTOR seek;
  DWORD returned = 0;
  HANDLE h;
  memset(extra, 0, sizeof(*extra));
  extra->removable = extra->rotational = extra->trim = extra->read_only = -1;
  snprintf(extra->bus, sizeof(extra->bus), "unknown");
  if(strncmp(device, "\\\\.\\", 4) != 0)
  {
    const DWORD attributes = GetFileAttributesA(device);
    snprintf(extra->bus, sizeof(extra->bus), "image");
    extra->removable = extra->rotational = extra->trim = 0;
    extra->read_only = (attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_READONLY)) ? 1 : 0;
    return;
  }
  if(strncmp(device, physical, sizeof(physical) - 1) == 0)
    extra->system = atoi(device + sizeof(physical) - 1) == system_disk_number();
  else
  {
    const char letter = system_drive_letter();
    extra->volume = 1;
    extra->system = letter != 0 && (device[4] == letter || device[4] == letter + 32);
  }
  h = CreateFileA(device, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
  if(h == INVALID_HANDLE_VALUE)
    return;
  if(query_property(h, StorageDeviceProperty, buffer, sizeof(buffer)) == 0)
  {
    extra->removable = descriptor->RemovableMedia ? 1 : 0;
    snprintf(extra->bus, sizeof(extra->bus), "%s", bus_name(descriptor->BusType));
    if(descriptor->ProductRevisionOffset != 0 && descriptor->ProductRevisionOffset < sizeof(buffer))
      snprintf(extra->firmware, sizeof(extra->firmware), "%s",
          (const char *)buffer + descriptor->ProductRevisionOffset);
    if(descriptor->ProductIdOffset != 0 && descriptor->ProductIdOffset < sizeof(buffer))
      snprintf(extra->model, sizeof(extra->model), "%s",
          (const char *)buffer + descriptor->ProductIdOffset);
  }
  memset(&trim, 0, sizeof(trim));
  if(query_property(h, StorageDeviceTrimProperty, &trim, sizeof(trim)) == 0)
    extra->trim = trim.TrimEnabled ? 1 : 0;
  memset(&seek, 0, sizeof(seek));
  if(query_property(h, StorageDeviceSeekPenaltyProperty, &seek, sizeof(seek)) == 0)
    extra->rotational = seek.IncursSeekPenalty ? 1 : 0;
  if(DeviceIoControl(h, IOCTL_DISK_IS_WRITABLE, NULL, 0, NULL, 0, &returned, NULL))
    extra->read_only = 0;
  else if(GetLastError() == ERROR_WRITE_PROTECT)
    extra->read_only = 1;
  CloseHandle(h);
}

/* UTF-8 to the UTF-16 Windows' own functions take; NULL (errno set) if it isn't UTF-8. */
static wchar_t *wide_path(const char *path)
{
  const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
  wchar_t *wide;
  if(n <= 0)
  {
    errno = EINVAL;
    return NULL;
  }
  wide = malloc((size_t)n * sizeof(wchar_t));
  if(wide == NULL)
  {
    errno = ENOMEM;
    return NULL;
  }
  MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, n);
  return wide;
}

int platform_create_file(const char *path)
{
  wchar_t *wide = wide_path(path);
  int fd;
  if(wide == NULL)
    return -1;
  fd = _wopen(wide, _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
  free(wide);
  return fd;
}

int platform_remove_file(const char *path)
{
  wchar_t *wide = wide_path(path);
  int result;
  if(wide == NULL)
    return -1;
  result = _wunlink(wide);
  free(wide);
  return result;
}

int platform_make_folder(const char *path)
{
  wchar_t *wide = wide_path(path);
  int result;
  if(wide == NULL)
    return -1;
  result = _wmkdir(wide);
  free(wide);
  return result;
}

int platform_remove_folder(const char *path)
{
  wchar_t *wide = wide_path(path);
  int result;
  if(wide == NULL)
    return -1;
  result = _wrmdir(wide);
  free(wide);
  return result;
}

int platform_move_over(const char *from, const char *to)
{
  wchar_t *wide_from = wide_path(from);
  wchar_t *wide_to = wide_path(to);
  int result = -1;
  if(wide_from != NULL && wide_to != NULL)
  {
    if(MoveFileExW(wide_from, wide_to, MOVEFILE_REPLACE_EXISTING))
      result = 0;
    else
      errno = GetLastError() == ERROR_ACCESS_DENIED ? EACCES : EIO;
  }
  free(wide_from);
  free(wide_to);
  return result;
}

int platform_set_file_time(int fd, time_t when)
{
  struct __utimbuf64 times;
  times.actime = when;
  times.modtime = when;
  return _futime64(fd, &times);
}

static int wide_stat_mode(const char *path, const int mask)
{
  wchar_t *wide = wide_path(path);
  struct _stat64 st;
  int ok;
  if(wide == NULL)
    return 0;
  ok = _wstat64(wide, &st) == 0 && (st.st_mode & _S_IFMT) == mask;
  free(wide);
  return ok;
}

int platform_is_folder(const char *path)
{
  return wide_stat_mode(path, _S_IFDIR);
}

int platform_is_file(const char *path)
{
  return wide_stat_mode(path, _S_IFREG);
}

static FILE *open_wide(const char *path, const wchar_t *mode)
{
  wchar_t *wide = wide_path(path);
  FILE *f;
  if(wide == NULL)
    return NULL;
  f = _wfopen(wide, mode);
  free(wide);
  return f;
}

FILE *platform_open_to_read(const char *path)
{
  return open_wide(path, L"rb");
}

FILE *platform_open_to_write(const char *path)
{
  return open_wide(path, L"wb");
}

FILE *platform_open_to_append(const char *path)
{
  return open_wide(path, L"ab");
}

/* ---- Writing to a drive or an image (commit and undo) --------------------------------- */

#define LOCKED_MAX 32

struct platform_device
{
  HANDLE h;
  uint64_t size;
  int block;        /* a drive or a volume: whole sectors only, through an aligned buffer */
  int volume;       /* \\.\X: rather than \\.\PhysicalDriveN */
  DWORD sector;
  HANDLE locked[LOCKED_MAX];  /* the drive's volumes, locked and dismounted while it is written */
  int nlocked;
  DWORD code;       /* Windows' error for the last read, write or sync that failed */
  char why[300];
};

/* Windows' error for the last raw_read or raw_write that failed. */
static DWORD last_code;

/* Windows' own words for an error, in UTF-8. */
static void windows_error(const DWORD code, char *text, const size_t size)
{
  wchar_t wide[400];
  const DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0,
      wide, (DWORD)(sizeof(wide) / sizeof(wide[0])), NULL);
  const int len = n > 0 ? WideCharToMultiByte(CP_UTF8, 0, wide, (int)n, text, (int)size - 1, NULL, NULL) : 0;
  size_t end;
  if(len <= 0)
  {
    snprintf(text, size, "error %lu", (unsigned long)code);
    return;
  }
  end = (size_t)len;
  text[end] = '\0';
  while(end > 0 && (text[end - 1] == '\n' || text[end - 1] == '\r' || text[end - 1] == ' ' || text[end - 1] == '.'))
    text[--end] = '\0';
}

/* 1 if any part of the volume open as h is on physical drive disk, 0 if none is, -1 if
   Windows can't say (a CD drive, say). */
static int volume_on_disk(HANDLE h, const DWORD disk)
{
  BYTE buffer[sizeof(VOLUME_DISK_EXTENTS) + 16 * sizeof(DISK_EXTENT)];
  VOLUME_DISK_EXTENTS *extents = (VOLUME_DISK_EXTENTS *)buffer;
  DWORD returned = 0;
  DWORD i;
  if(!DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, buffer, sizeof(buffer), &returned, NULL))
    return -1;
  for(i = 0; i < extents->NumberOfDiskExtents && i < 17; i++)
  {
    if(extents->Extents[i].DiskNumber == disk)
      return 1;
  }
  return 0;
}

/* Whether the running Windows is on physical drive disk (any part of its volume). */
static int windows_is_on(const DWORD disk)
{
  char windir[MAX_PATH];
  char volume[8];
  HANDLE h;
  int on;
  if(GetSystemWindowsDirectoryA(windir, sizeof(windir)) < 2 || windir[1] != ':')
    return 0;
  snprintf(volume, sizeof(volume), "\\\\.\\%c:", windir[0]);
  h = CreateFileA(volume, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
  if(h == INVALID_HANDLE_VALUE)
    return 0;
  on = volume_on_disk(h, disk);
  CloseHandle(h);
  return on == 1;
}

/* Where a volume (\\?\Volume{...}\) is mounted, for messages: "E:", or "E: and F:\Data". */
static void volume_places(const wchar_t *name, char *out, const size_t size)
{
  wchar_t paths[1024];
  DWORD length = 0;
  const wchar_t *p;
  size_t count = 0;
  out[0] = '\0';
  if(!GetVolumePathNamesForVolumeNameW(name, paths, (DWORD)(sizeof(paths) / sizeof(paths[0])), &length))
    return;
  for(p = paths; *p != L'\0'; p += wcslen(p) + 1)
    count++;
  for(p = paths; *p != L'\0' && count > 0; p += wcslen(p) + 1, count--)
  {
    char one[MAX_PATH * 3];
    const size_t n = wcslen(p);
    const int len = WideCharToMultiByte(CP_UTF8, 0, p, (int)n, one, (int)sizeof(one) - 1, NULL, NULL);
    size_t used = strlen(out);
    if(len <= 0)
      continue;
    one[len] = '\0';
    /* "E:\" reads as E: */
    if(len == 3 && one[1] == ':' && one[2] == '\\')
      one[2] = '\0';
    snprintf(out + used, size - used, "%s%s", used == 0 ? "" : count == 1 ? " and " : ", ", one);
  }
}

/* FSCTL_LOCK_VOLUME fails while anything has a file open on the volume; something that
   only looked (the indexer, an antivirus scan) lets go soon, so it is tried for a second. */
static int lock_volume(HANDLE h)
{
  int tries;
  for(tries = 0; tries < 5; tries++)
  {
    DWORD returned = 0;
    if(DeviceIoControl(h, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &returned, NULL))
      return 1;
    Sleep(200);
  }
  return 0;
}

static void unlock_volumes(platform_device_t *d)
{
  while(d->nlocked > 0)
  {
    DWORD returned = 0;
    HANDLE h = d->locked[--d->nlocked];
    DeviceIoControl(h, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &returned, NULL);
    CloseHandle(h);
  }
}

/* Locks and dismounts one volume (wide: its name, no trailing backslash) and returns the
   handle that holds the lock; the volume mounts again once it is let go. On failure
   INVALID_HANDLE_VALUE with a message, and *busy when something is using the volume. */
static HANDLE lock_and_dismount(const wchar_t *wide, const char *places, int *busy, char *error, size_t size)
{
  DWORD returned = 0;
  HANDLE h = CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
      OPEN_EXISTING, 0, NULL);
  if(h == INVALID_HANDLE_VALUE)
  {
    char text[300];
    windows_error(GetLastError(), text, sizeof(text));
    snprintf(error, size, "Salvor couldn't open %s to lock it: %s. Nothing was written.",
        places[0] != '\0' ? places : "a volume on this drive", text);
    return INVALID_HANDLE_VALUE;
  }
  if(!lock_volume(h))
  {
    *busy = 1;
    if(places[0] != '\0')
      snprintf(error, size, "Something is using %s: a file or folder there is open, or a program is reading "
          "it. Close it and try again. Nothing was written.", places);
    else
      snprintf(error, size, "Something is using a volume on this drive: a program has it open. Close it and "
          "try again. Nothing was written.");
    CloseHandle(h);
    return INVALID_HANDLE_VALUE;
  }
  if(!DeviceIoControl(h, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &returned, NULL))
  {
    char text[300];
    windows_error(GetLastError(), text, sizeof(text));
    snprintf(error, size, "Windows couldn't take %s offline for the write: %s. Nothing was written.",
        places[0] != '\0' ? places : "a volume on this drive", text);
    DeviceIoControl(h, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &returned, NULL);
    CloseHandle(h);
    return INVALID_HANDLE_VALUE;
  }
  return h;
}

/* Every volume on physical drive disk, locked and dismounted, so Windows lets the drive
   be written and no filesystem writes over what Salvor writes. 0, or -1 with a message
   (nothing is left locked). */
static int lock_drive_volumes(platform_device_t *d, const DWORD disk, int *busy, char *error, size_t size)
{
  wchar_t name[MAX_PATH];
  HANDLE find = FindFirstVolumeW(name, MAX_PATH);
  if(find == INVALID_HANDLE_VALUE)
    return 0;
  do
  {
    const size_t n = wcslen(name);
    char places[300];
    HANDLE probe;
    HANDLE h;
    int on;
    if(n < 2 || name[n - 1] != L'\\')
      continue;
    /* The volume opens without its trailing backslash. */
    name[n - 1] = L'\0';
    probe = CreateFileW(name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    on = probe == INVALID_HANDLE_VALUE ? -1 : volume_on_disk(probe, disk);
    if(probe != INVALID_HANDLE_VALUE)
      CloseHandle(probe);
    if(on != 1)
      continue;
    name[n - 1] = L'\\';
    volume_places(name, places, sizeof(places));
    name[n - 1] = L'\0';
    if(d->nlocked >= LOCKED_MAX)
    {
      snprintf(error, size, "This drive has more volumes than Salvor can lock at once (%d). Nothing was written.",
          LOCKED_MAX);
      break;
    }
    h = lock_and_dismount(name, places, busy, error, size);
    if(h == INVALID_HANDLE_VALUE)
      break;
    d->locked[d->nlocked++] = h;
  } while(FindNextVolumeW(find, name, MAX_PATH));
  FindVolumeClose(find);
  if(error[0] != '\0')
  {
    unlock_volumes(d);
    return -1;
  }
  return 0;
}

static int open_drive(platform_device_t *d, const char *path, int *busy, char *error, size_t size)
{
  static const char system_message[] =
      "Windows is running from this drive, so it can't be written while Windows uses it. Make an image of "
      "it (Create image) and work on that, or start the computer from a USB stick and run Salvor there. "
      "Nothing was written.";
  wchar_t *wide = wide_path(path);
  const char *rest = path + 4;
  const int volume = rest[0] != '\0' && rest[1] == ':' && rest[2] == '\0';
  GET_LENGTH_INFORMATION length;
  DISK_GEOMETRY geometry;
  DWORD returned = 0;
  if(wide == NULL)
  {
    snprintf(error, size, "Salvor couldn't open %s to write: the name isn't valid.", path);
    return -1;
  }
  d->block = 1;
  d->volume = volume;
  if(volume)
  {
    char places[8];
    const char letter = system_drive_letter();
    if(letter != 0 && (rest[0] == letter || rest[0] == letter + 32 || rest[0] + 32 == letter))
    {
      *busy = 2;
      snprintf(error, size, "%s", system_message);
      free(wide);
      return -1;
    }
    snprintf(places, sizeof(places), "%c:", rest[0]);
    error[0] = '\0';
    d->h = lock_and_dismount(wide, places, busy, error, size);
    free(wide);
    if(d->h == INVALID_HANDLE_VALUE)
      return -1;
  }
  else
  {
    STORAGE_DEVICE_NUMBER number;
    HANDLE probe = CreateFileW(wide, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if(probe == INVALID_HANDLE_VALUE
       || !DeviceIoControl(probe, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &number, sizeof(number), &returned, NULL)
       || number.DeviceType != FILE_DEVICE_DISK)
    {
      char text[300];
      windows_error(probe == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_NOT_SUPPORTED, text, sizeof(text));
      snprintf(error, size, "Salvor couldn't open %s to write: %s", path, text);
      if(probe != INVALID_HANDLE_VALUE)
        CloseHandle(probe);
      free(wide);
      return -1;
    }
    CloseHandle(probe);
    if(windows_is_on(number.DeviceNumber))
    {
      *busy = 2;
      snprintf(error, size, "%s", system_message);
      free(wide);
      return -1;
    }
    error[0] = '\0';
    if(lock_drive_volumes(d, number.DeviceNumber, busy, error, size) < 0)
    {
      free(wide);
      return -1;
    }
    /* Shared: Windows itself keeps the drive open. Its volumes are locked, so nothing
       else writes to them. */
    d->h = CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        OPEN_EXISTING, 0, NULL);
    free(wide);
    if(d->h == INVALID_HANDLE_VALUE)
    {
      char text[300];
      const DWORD code = GetLastError();
      windows_error(code, text, sizeof(text));
      snprintf(error, size, code == ERROR_ACCESS_DENIED ?
          "Salvor needs admin rights to write to %s (%s)." : "Salvor couldn't open %s to write: %s", path, text);
      unlock_volumes(d);
      return -1;
    }
  }
  if(!DeviceIoControl(d->h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &length, sizeof(length), &returned, NULL))
  {
    char text[300];
    windows_error(GetLastError(), text, sizeof(text));
    snprintf(error, size, "Salvor couldn't find the size of %s: %s", path, text);
    return -1;
  }
  d->size = (uint64_t)length.Length.QuadPart;
  d->sector = 512;
  if(DeviceIoControl(d->h, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &geometry, sizeof(geometry), &returned, NULL)
     && geometry.BytesPerSector >= 512 && (geometry.BytesPerSector & (geometry.BytesPerSector - 1)) == 0)
    d->sector = geometry.BytesPerSector;
  return 0;
}

platform_device_t *platform_device_open(const char *path, int *busy, char *error, size_t size)
{
  platform_device_t *d;
  wchar_t *wide;
  HANDLE h;
  LARGE_INTEGER length;
  *busy = 0;
  d = calloc(1, sizeof(*d));
  if(d == NULL)
  {
    snprintf(error, size, "Out of memory.");
    return NULL;
  }
  d->h = INVALID_HANDLE_VALUE;
  /* \\.\PhysicalDriveN and \\.\C: : their volumes locked and dismounted first. */
  if(strncmp(path, "\\\\.\\", 4) == 0 || strncmp(path, "\\\\?\\", 4) == 0)
  {
    if(open_drive(d, path, busy, error, size) < 0)
    {
      platform_device_close(d);
      return NULL;
    }
    return d;
  }
  wide = wide_path(path);
  if(wide == NULL)
  {
    snprintf(error, size, "Salvor couldn't open %s to write: the name isn't valid.", path);
    free(d);
    return NULL;
  }
  /* No sharing: nothing else may read or write the image while this writes. */
  h = CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  free(wide);
  if(h == INVALID_HANDLE_VALUE)
  {
    const DWORD code = GetLastError();
    char text[300];
    if(code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION)
    {
      *busy = 1;
      snprintf(error, size, "%s is open in another program. Close it there and try again.", path);
    }
    else if(code == ERROR_ACCESS_DENIED || code == ERROR_WRITE_PROTECT)
      snprintf(error, size, "%s is read-only, or Salvor isn't allowed to write to it.", path);
    else
    {
      windows_error(code, text, sizeof(text));
      snprintf(error, size, "Salvor couldn't open %s to write: %s", path, text);
    }
    free(d);
    return NULL;
  }
  if(!GetFileSizeEx(h, &length))
  {
    char text[300];
    windows_error(GetLastError(), text, sizeof(text));
    snprintf(error, size, "Salvor couldn't find the size of %s: %s", path, text);
    CloseHandle(h);
    free(d);
    return NULL;
  }
  d->h = h;
  d->size = (uint64_t)length.QuadPart;
  return d;
}

uint64_t platform_device_size(const platform_device_t *d)
{
  return d->size;
}

static int windows_errno(const DWORD code)
{
  switch(code)
  {
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
      return ENOSPC;
    case ERROR_ACCESS_DENIED:
    case ERROR_WRITE_PROTECT:
      return EACCES;
    default:
      return EIO;
  }
}

static int raw_read(HANDLE h, unsigned char *p, size_t size, uint64_t offset)
{
  while(size > 0)
  {
    OVERLAPPED at;
    DWORD n = 0;
    const DWORD want = size > 0x40000000u ? 0x40000000u : (DWORD)size;
    memset(&at, 0, sizeof(at));
    at.Offset = (DWORD)offset;
    at.OffsetHigh = (DWORD)(offset >> 32);
    if(!ReadFile(h, p, want, &n, &at) || n == 0)
    {
      last_code = GetLastError();
      errno = n == 0 && last_code == ERROR_SUCCESS ? EIO : windows_errno(last_code);
      return -1;
    }
    p += n;
    size -= n;
    offset += n;
  }
  return 0;
}

static int raw_write(HANDLE h, const unsigned char *p, size_t size, uint64_t offset)
{
  while(size > 0)
  {
    OVERLAPPED at;
    DWORD n = 0;
    const DWORD want = size > 0x40000000u ? 0x40000000u : (DWORD)size;
    memset(&at, 0, sizeof(at));
    at.Offset = (DWORD)offset;
    at.OffsetHigh = (DWORD)(offset >> 32);
    if(!WriteFile(h, p, want, &n, &at) || n == 0)
    {
      last_code = GetLastError();
      errno = n == 0 && last_code == ERROR_SUCCESS ? ENOSPC : windows_errno(last_code);
      return -1;
    }
    p += n;
    size -= n;
    offset += n;
  }
  return 0;
}

/* A drive reads and writes whole sectors only, from a buffer aligned to them: the
   sectors around [offset, offset+size) go through one, and a write puts back the bytes
   around the change as they were. */
static int drive_io(platform_device_t *d, unsigned char *buf, const size_t size, const uint64_t offset, const int write)
{
  const uint64_t first = offset - offset % d->sector;
  const uint64_t last = (offset + size + d->sector - 1) / d->sector * d->sector;
  const size_t span = (size_t)(last - first);
  unsigned char *bounce = _aligned_malloc(span, d->sector > 4096 ? d->sector : 4096);
  int result;
  if(bounce == NULL)
  {
    errno = ENOMEM;
    return -1;
  }
  if(write && (first != offset || span != size))
    result = raw_read(d->h, bounce, span, first);
  else
    result = 0;
  if(result == 0 && write)
  {
    memcpy(bounce + (offset - first), buf, size);
    result = raw_write(d->h, bounce, span, first);
  }
  else if(result == 0)
  {
    result = raw_read(d->h, bounce, span, first);
    if(result == 0)
      memcpy(buf, bounce + (offset - first), size);
  }
  _aligned_free(bounce);
  return result;
}

int platform_device_read(platform_device_t *d, void *buf, size_t size, uint64_t offset)
{
  int result;
  last_code = ERROR_SUCCESS;
  result = d->block ? drive_io(d, buf, size, offset, 0) : raw_read(d->h, buf, size, offset);
  d->code = result < 0 ? last_code : ERROR_SUCCESS;
  return result;
}

int platform_device_write(platform_device_t *d, const void *buf, size_t size, uint64_t offset)
{
  int result;
  last_code = ERROR_SUCCESS;
  result = d->block ? drive_io(d, (unsigned char *)buf, size, offset, 1) : raw_write(d->h, buf, size, offset);
  d->code = result < 0 ? last_code : ERROR_SUCCESS;
  return result;
}

/* Flushes every physical drive the volume open as h lies on: once a volume is
   dismounted, its file system is gone and the volume itself may refuse a flush, while
   what was written still waits in the drives' caches. */
static int flush_drives_under(HANDLE h, DWORD *code)
{
  BYTE buffer[sizeof(VOLUME_DISK_EXTENTS) + 16 * sizeof(DISK_EXTENT)];
  VOLUME_DISK_EXTENTS *extents = (VOLUME_DISK_EXTENTS *)buffer;
  DWORD returned = 0;
  DWORD i;
  if(!DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, buffer, sizeof(buffer), &returned, NULL)
     || extents->NumberOfDiskExtents == 0)
    return 0;
  for(i = 0; i < extents->NumberOfDiskExtents && i < 17; i++)
  {
    wchar_t name[40];
    HANDLE drive;
    BOOL flushed;
    _snwprintf(name, sizeof(name) / sizeof(name[0]), L"\\\\.\\PhysicalDrive%lu",
        (unsigned long)extents->Extents[i].DiskNumber);
    name[sizeof(name) / sizeof(name[0]) - 1] = L'\0';
    drive = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        OPEN_EXISTING, 0, NULL);
    if(drive == INVALID_HANDLE_VALUE)
    {
      *code = GetLastError();
      return 0;
    }
    flushed = FlushFileBuffers(drive);
    if(!flushed)
      *code = GetLastError();
    CloseHandle(drive);
    if(!flushed)
      return 0;
  }
  return 1;
}

int platform_device_sync(platform_device_t *d)
{
  DWORD code;
  d->code = ERROR_SUCCESS;
  if(FlushFileBuffers(d->h))
    return 0;
  code = GetLastError();
  if(d->volume && flush_drives_under(d->h, &code))
    return 0;
  d->code = code;
  errno = windows_errno(code);
  return -1;
}

const char *platform_device_error(platform_device_t *d, int e)
{
  if(d == NULL || d->code == ERROR_SUCCESS)
    return strerror(e);
  windows_error(d->code, d->why, sizeof(d->why));
  return d->why;
}

/* Windows reads a whole drive's partition table again while its volumes are still
   locked; they mount again, from the new table, once they are let go (close). */
int platform_device_reread(platform_device_t *d, const struct layout_s *layout, platform_kept_t *kept,
    size_t max, size_t *nkept, char *error, size_t size)
{
  DWORD returned = 0;
  (void)layout;
  (void)kept;
  (void)max;
  (void)nkept;
  if(!d->block || d->volume)
    return 0;
  if(DeviceIoControl(d->h, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &returned, NULL))
    return 1;
  {
    char text[300];
    windows_error(GetLastError(), text, sizeof(text));
    snprintf(error, size, "Windows couldn't read the new partition table (%s), so it keeps the old partition "
        "list until the drive is plugged in again or the computer restarts.", text);
  }
  return -1;
}

void platform_device_close(platform_device_t *d)
{
  if(d == NULL)
    return;
  if(d->h != INVALID_HANDLE_VALUE)
  {
    if(d->volume)
    {
      DWORD returned = 0;
      DeviceIoControl(d->h, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &returned, NULL);
    }
    CloseHandle(d->h);
  }
  unlock_volumes(d);
  free(d);
}
