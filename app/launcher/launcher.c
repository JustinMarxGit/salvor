/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * salvor.exe at the top of a Windows copy of Salvor. It starts the newest
 * app-<version>\salvor.exe beside it and passes on its command line, so an update can
 * add a version folder while the old version is still running (docs/updates.md).
 *
 * Versions the updater recorded as failed (updates/failedVersions in Salvor's
 * settings, separated by spaces: salvor.ini beside this program for a portable copy,
 * otherwise the registry) are skipped while another one is there. The launcher keeps
 * no state of its own, and it exits once Salvor has started; SALVOR_LAUNCHER_WAIT=1
 * makes it wait and return Salvor's exit code instead (CI and the tests use that).
 * While it waits, stopping the launcher stops Salvor too.
 */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdlib.h>
#include <wchar.h>

#define VERSION_MAX 64
#define FAILED_MAX 1024

/* ---- versions, ordered as semantic versioning orders them --------------------------- */

typedef struct {
  unsigned long long core[3];
  const wchar_t *pre; /* after '-', up to '+' or the end; NULL for a release */
  size_t pre_len;
} version_t;

static int parse_number(const wchar_t **s, unsigned long long *out)
{
  const wchar_t *p = *s;
  unsigned long long n = 0;
  if(*p < L'0' || *p > L'9')
    return 0;
  if(*p == L'0' && p[1] >= L'0' && p[1] <= L'9')
    return 0; /* no leading zeros */
  while(*p >= L'0' && *p <= L'9')
  {
    if(n > 100000000000ULL)
      return 0;
    n = n * 10 + (unsigned long long)(*p - L'0');
    p++;
  }
  *s = p;
  *out = n;
  return 1;
}

static int parse_version(const wchar_t *s, version_t *v)
{
  int i;
  for(i = 0; i < 3; i++)
  {
    if(!parse_number(&s, &v->core[i]))
      return 0;
    if(i < 2 && *s++ != L'.')
      return 0;
  }
  v->pre = NULL;
  v->pre_len = 0;
  if(*s == L'-')
  {
    v->pre = ++s;
    while(*s != 0 && *s != L'+')
      s++;
    v->pre_len = (size_t)(s - v->pre);
    if(v->pre_len == 0)
      return 0;
  }
  return *s == 0 || *s == L'+';
}

static int all_digits(const wchar_t *s, size_t n)
{
  size_t i;
  for(i = 0; i < n; i++)
    if(s[i] < L'0' || s[i] > L'9')
      return 0;
  return n > 0;
}

/* One dot-separated identifier of a pre-release: numbers by value, and before words. */
static int compare_identifier(const wchar_t *a, size_t an, const wchar_t *b, size_t bn)
{
  const int ad = all_digits(a, an), bd = all_digits(b, bn);
  size_t i;
  if(ad && bd)
  {
    if(an != bn)
      return an < bn ? -1 : 1;
  }
  else if(ad != bd)
    return ad ? -1 : 1;
  for(i = 0; i < an && i < bn; i++)
    if(a[i] != b[i])
      return a[i] < b[i] ? -1 : 1;
  return an == bn ? 0 : (an < bn ? -1 : 1);
}

static int compare_versions(const version_t *a, const version_t *b)
{
  size_t ai = 0, bi = 0;
  int i;
  for(i = 0; i < 3; i++)
    if(a->core[i] != b->core[i])
      return a->core[i] < b->core[i] ? -1 : 1;
  /* A release comes after its own pre-releases. */
  if(a->pre == NULL || b->pre == NULL)
    return a->pre == b->pre ? 0 : (a->pre == NULL ? 1 : -1);
  while(ai < a->pre_len && bi < b->pre_len)
  {
    size_t ae = ai, be = bi;
    int c;
    while(ae < a->pre_len && a->pre[ae] != L'.')
      ae++;
    while(be < b->pre_len && b->pre[be] != L'.')
      be++;
    c = compare_identifier(a->pre + ai, ae - ai, b->pre + bi, be - bi);
    if(c != 0)
      return c;
    ai = ae + 1;
    bi = be + 1;
  }
  if(ai < a->pre_len)
    return 1;
  return bi < b->pre_len ? -1 : 0;
}

/* ---- what the updater recorded ------------------------------------------------------ */

static void failed_versions(const wchar_t *root, wchar_t *out, DWORD out_len)
{
  wchar_t ini[MAX_PATH + 16];
  DWORD size = out_len * sizeof(wchar_t);
  out[0] = 0;
  if(_snwprintf(ini, MAX_PATH + 16, L"%ls\\salvor.ini", root) < 0)
    return;
  ini[MAX_PATH + 15] = 0;
  if(GetFileAttributesW(ini) != INVALID_FILE_ATTRIBUTES)
  {
    GetPrivateProfileStringW(L"updates", L"failedVersions", L"", out, out_len, ini);
    return;
  }
  if(RegGetValueW(HKEY_CURRENT_USER, L"Software\\Salvor\\Salvor\\updates", L"failedVersions",
        RRF_RT_REG_SZ, NULL, out, &size) != ERROR_SUCCESS)
    out[0] = 0;
}

/* Whether name is one of the versions in list, which are separated by spaces. */
static int listed(const wchar_t *list, const wchar_t *name)
{
  const size_t n = wcslen(name);
  const wchar_t *p = list;
  while(*p != 0)
  {
    const wchar_t *end;
    while(*p == L' ')
      p++;
    end = p;
    while(*end != 0 && *end != L' ')
      end++;
    if(n > 0 && (size_t)(end - p) == n && wcsncmp(p, name, n) == 0)
      return 1;
    p = end;
  }
  return 0;
}

/* ---- the newest app-<version> folder ------------------------------------------------ */

static int find_newest(const wchar_t *root, const wchar_t *skip, wchar_t *best, size_t best_len)
{
  wchar_t pattern[MAX_PATH + 16];
  WIN32_FIND_DATAW found;
  HANDLE search;
  version_t best_version = {{0, 0, 0}, NULL, 0};
  int have = 0;
  if(_snwprintf(pattern, MAX_PATH + 16, L"%ls\\app-*", root) < 0)
    return 0;
  pattern[MAX_PATH + 15] = 0;
  search = FindFirstFileW(pattern, &found);
  if(search == INVALID_HANDLE_VALUE)
    return 0;
  do
  {
    wchar_t program[MAX_PATH * 2];
    version_t v;
    const wchar_t *name = found.cFileName + 4;
    /* The pattern can also match a folder by its short 8.3 name. */
    if(!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || wcslen(found.cFileName) < 5
        || _wcsnicmp(found.cFileName, L"app-", 4) != 0 || wcslen(name) >= VERSION_MAX)
      continue;
    if(!parse_version(name, &v) || (skip != NULL && listed(skip, name)))
      continue;
    if(_snwprintf(program, MAX_PATH * 2, L"%ls\\%ls\\salvor.exe", root, found.cFileName) < 0)
      continue;
    program[MAX_PATH * 2 - 1] = 0;
    if(GetFileAttributesW(program) == INVALID_FILE_ATTRIBUTES)
      continue;
    if(!have || compare_versions(&v, &best_version) > 0)
    {
      wcsncpy(best, found.cFileName, best_len - 1);
      best[best_len - 1] = 0;
      /* best_version points into best, which outlives the search. */
      parse_version(best + 4, &best_version);
      have = 1;
    }
  } while(FindNextFileW(search, &found));
  FindClose(search);
  return have;
}

/* The command line after the program's own name, as Windows passed it. */
static const wchar_t *arguments(const wchar_t *line)
{
  if(*line == L'"')
  {
    line++;
    while(*line != 0 && *line != L'"')
      line++;
    if(*line == L'"')
      line++;
  }
  else
  {
    while(*line != 0 && *line != L' ' && *line != L'\t')
      line++;
  }
  while(*line == L' ' || *line == L'\t')
    line++;
  return line;
}

/* A handle Salvor can inherit; a missing one stays missing. */
static HANDLE inheritable(HANDLE handle)
{
  if(handle != NULL && handle != INVALID_HANDLE_VALUE)
    SetHandleInformation(handle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
  return handle;
}

static int complain(const wchar_t *root)
{
  wchar_t text[MAX_PATH + 512];
  _snwprintf(text, MAX_PATH + 512,
      L"Salvor's program files are missing from %ls.\n\n"
      L"Download Salvor again from https://github.com/JustinMarxGit/salvor/releases.", root);
  text[MAX_PATH + 511] = 0;
  MessageBoxW(NULL, text, L"Salvor", MB_OK | MB_ICONERROR);
  return 1;
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command_line, int show)
{
  wchar_t root[MAX_PATH];
  wchar_t skip[FAILED_MAX];
  wchar_t folder[MAX_PATH];
  wchar_t old_launcher[MAX_PATH + 16];
  wchar_t *line;
  const wchar_t *args;
  size_t line_len;
  DWORD n;
  wchar_t *slash;
  STARTUPINFOW mine;
  STARTUPINFOW startup;
  PROCESS_INFORMATION process;
  BOOL inherit = FALSE;
  int wait;
  HANDLE job = NULL;
  wchar_t wait_value[8];
  DWORD exit_code = 0;
  (void)instance;
  (void)previous;
  (void)command_line;
  (void)show;

  n = GetModuleFileNameW(NULL, root, MAX_PATH);
  if(n == 0 || n >= MAX_PATH)
    return 1;
  slash = wcsrchr(root, L'\\');
  if(slash == NULL)
    return 1;
  *slash = 0;

  /* A launcher the updater replaced while it ran. */
  if(_snwprintf(old_launcher, MAX_PATH + 16, L"%ls\\salvor.exe.old", root) > 0)
  {
    old_launcher[MAX_PATH + 15] = 0;
    DeleteFileW(old_launcher);
  }

  failed_versions(root, skip, FAILED_MAX);
  if(!find_newest(root, skip[0] != 0 ? skip : NULL, folder, MAX_PATH)
      && !find_newest(root, NULL, folder, MAX_PATH))
    return complain(root);

  args = arguments(GetCommandLineW());
  line_len = wcslen(root) + wcslen(folder) + wcslen(args) + 32;
  line = (wchar_t *)malloc(line_len * sizeof(wchar_t));
  if(line == NULL)
    return 1;
  _snwprintf(line, line_len, L"\"%ls\\%ls\\salvor.exe\"%ls%ls", root, folder, args[0] != 0 ? L" " : L"", args);
  line[line_len - 1] = 0;

  /* How the shortcut asked for the window, and which shortcut it was (its path or its
     AppUserModelID), so Salvor's window starts and groups as the shortcut says. */
  GetStartupInfoW(&mine);
  ZeroMemory(&startup, sizeof(startup));
  startup.cb = sizeof(startup);
  startup.dwFlags = mine.dwFlags & (STARTF_USESHOWWINDOW | STARTF_TITLEISLINKNAME | STARTF_TITLEISAPPID);
  startup.wShowWindow = mine.wShowWindow;
  if(mine.dwFlags & (STARTF_TITLEISLINKNAME | STARTF_TITLEISAPPID))
    startup.lpTitle = mine.lpTitle;
  /* Output a script or CI redirected reaches Salvor too. */
  if(mine.dwFlags & STARTF_USESTDHANDLES)
  {
    startup.dwFlags |= STARTF_USESTDHANDLES;
    startup.hStdInput = inheritable(GetStdHandle(STD_INPUT_HANDLE));
    startup.hStdOutput = inheritable(GetStdHandle(STD_OUTPUT_HANDLE));
    startup.hStdError = inheritable(GetStdHandle(STD_ERROR_HANDLE));
    inherit = TRUE;
  }

  wait = GetEnvironmentVariableW(L"SALVOR_LAUNCHER_WAIT", wait_value, 8) > 0 && wait_value[0] == L'1';
  if(wait)
  {
    /* Closing the job (the launcher ends, or is stopped) stops Salvor and its engine. */
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    job = CreateJobObjectW(NULL, NULL);
    ZeroMemory(&limits, sizeof(limits));
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(job != NULL
        && !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
    {
      CloseHandle(job);
      job = NULL;
    }
  }

  ZeroMemory(&process, sizeof(process));
  if(!CreateProcessW(NULL, line, NULL, NULL, inherit, job != NULL ? CREATE_SUSPENDED : 0, NULL, NULL,
        &startup, &process))
  {
    free(line);
    return complain(root);
  }
  free(line);
  if(job != NULL)
  {
    AssignProcessToJobObject(job, process.hProcess);
    ResumeThread(process.hThread);
  }
  /* The user started the launcher, so Salvor's window may come to the front. */
  AllowSetForegroundWindow(process.dwProcessId);
  if(wait)
  {
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &exit_code);
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return (int)exit_code;
}
