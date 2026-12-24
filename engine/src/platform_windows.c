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

/* ---- Writing to an image (commit and undo) -------------------------------------------- */

struct platform_device
{
  HANDLE h;
  uint64_t size;
};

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

platform_device_t *platform_device_open(const char *path, int *busy, char *error, size_t size)
{
  platform_device_t *d;
  wchar_t *wide;
  HANDLE h;
  LARGE_INTEGER length;
  *busy = 0;
  /* \\.\PhysicalDriveN and \\.\C: need their volumes locked and dismounted before a
     write; until that is built, only images. */
  if(strncmp(path, "\\\\.\\", 4) == 0 || strncmp(path, "\\\\?\\", 4) == 0)
  {
    snprintf(error, size, "On Windows, Salvor can't write to drives yet, only to disk images. "
        "Make an image of the drive (Create image) and work on that, or use Salvor on Linux.");
    return NULL;
  }
  wide = wide_path(path);
  if(wide == NULL)
  {
    snprintf(error, size, "Salvor couldn't open %s to write: the name isn't valid.", path);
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
    return NULL;
  }
  if(!GetFileSizeEx(h, &length))
  {
    char text[300];
    windows_error(GetLastError(), text, sizeof(text));
    snprintf(error, size, "Salvor couldn't find the size of %s: %s", path, text);
    CloseHandle(h);
    return NULL;
  }
  d = calloc(1, sizeof(*d));
  if(d == NULL)
  {
    snprintf(error, size, "Out of memory.");
    CloseHandle(h);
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

int platform_device_read(platform_device_t *d, void *buf, size_t size, uint64_t offset)
{
  unsigned char *p = buf;
  while(size > 0)
  {
    OVERLAPPED at;
    DWORD n = 0;
    const DWORD want = size > 0x40000000u ? 0x40000000u : (DWORD)size;
    memset(&at, 0, sizeof(at));
    at.Offset = (DWORD)offset;
    at.OffsetHigh = (DWORD)(offset >> 32);
    if(!ReadFile(d->h, p, want, &n, &at) || n == 0)
    {
      errno = n == 0 && GetLastError() == ERROR_SUCCESS ? EIO : windows_errno(GetLastError());
      return -1;
    }
    p += n;
    size -= n;
    offset += n;
  }
  return 0;
}

int platform_device_write(platform_device_t *d, const void *buf, size_t size, uint64_t offset)
{
  const unsigned char *p = buf;
  while(size > 0)
  {
    OVERLAPPED at;
    DWORD n = 0;
    const DWORD want = size > 0x40000000u ? 0x40000000u : (DWORD)size;
    memset(&at, 0, sizeof(at));
    at.Offset = (DWORD)offset;
    at.OffsetHigh = (DWORD)(offset >> 32);
    if(!WriteFile(d->h, p, want, &n, &at) || n == 0)
    {
      errno = n == 0 && GetLastError() == ERROR_SUCCESS ? ENOSPC : windows_errno(GetLastError());
      return -1;
    }
    p += n;
    size -= n;
    offset += n;
  }
  return 0;
}

int platform_device_sync(platform_device_t *d)
{
  if(!FlushFileBuffers(d->h))
  {
    errno = windows_errno(GetLastError());
    return -1;
  }
  return 0;
}

int platform_device_reread(platform_device_t *d, const struct layout_s *layout, char *error, size_t size)
{
  (void)layout;
  (void)d;
  (void)error;
  (void)size;
  return 0;
}

void platform_device_close(platform_device_t *d)
{
  if(d == NULL)
    return;
  CloseHandle(d->h);
  free(d);
}
