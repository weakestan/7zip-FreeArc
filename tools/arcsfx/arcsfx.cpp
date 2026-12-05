// arcsfx.cpp - self-extracting stub for FreeArc (.arc) archives.
// Embeds unarc.exe and runs it as: unarc x "<self>" -dp "<exeDir>" -o+

#include <windows.h>

static void Log(const wchar_t *text)
{
  wchar_t path[MAX_PATH * 2];
  GetTempPathW(MAX_PATH * 2, path);
  wcscat(path, L"arcsfx.log");
  HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
  if (h == INVALID_HANDLE_VALUE) return;
  DWORD w = 0;
  WriteFile(h, text, (DWORD)(wcslen(text) * sizeof(wchar_t)), &w, NULL);
  WriteFile(h, L"\r\n", 4, &w, NULL);
  CloseHandle(h);
}

static bool ExtractResource(int id, const wchar_t *path)
{
  HRSRC res = FindResourceW(NULL, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
  if (!res) return false;
  HGLOBAL glob = LoadResource(NULL, res);
  if (!glob) return false;
  const void *data = LockResource(glob);
  const DWORD size = SizeofResource(NULL, res);
  if (!data || size == 0) return false;
  HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const BOOL ok = WriteFile(h, data, size, &written, NULL);
  CloseHandle(h);
  return ok && written == size;
}

static void Quote(wchar_t *dst, const wchar_t *src)
{
  wcscpy(dst, L"\"");
  wcscat(dst, src);
  wcscat(dst, L"\"");
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
{
  wchar_t self[MAX_PATH * 2];
  GetModuleFileNameW(NULL, self, MAX_PATH * 2);

  wchar_t exeDir[MAX_PATH * 2];
  wcscpy(exeDir, self);
  {
    wchar_t *slash = wcsrchr(exeDir, L'\\');
    if (slash) *slash = 0;
  }

  wchar_t tmp[MAX_PATH * 2];
  GetTempPathW(MAX_PATH * 2, tmp);
  wchar_t unarc[MAX_PATH * 2];
  wsprintfW(unarc, L"%sfa_sfx_unarc_%lu.exe", tmp, (unsigned long)GetCurrentProcessId());
  if (!ExtractResource(1, unarc))
  {
    MessageBoxW(NULL, L"Cannot extract the embedded unarc.exe.", L"FreeArc SFX", MB_ICONERROR);
    return 1;
  }

  wchar_t qSelf[MAX_PATH * 4];
  wchar_t qDir[MAX_PATH * 4];
  Quote(qSelf, self);
  Quote(qDir, exeDir);

  wchar_t cmd[MAX_PATH * 8];
  cmd[0] = 0;
  wcscat(cmd, L"\"");
  wcscat(cmd, unarc);
  wcscat(cmd, L"\" x ");
  wcscat(cmd, qSelf);
  wcscat(cmd, L" -dp ");
  wcscat(cmd, qDir);
  wcscat(cmd, L" -o+");
  Log(L"cmd="); Log(cmd);

  STARTUPINFOW si;
  PROCESS_INFORMATION pi;
  ZeroMemory(&si, sizeof(si));
  si.cb = sizeof(si);
  ZeroMemory(&pi, sizeof(pi));
  const BOOL started = CreateProcessW(unarc, cmd, NULL, NULL, FALSE, 0, NULL, exeDir, &si, &pi);
  Log(L"started=");
  { wchar_t w[32]; wsprintfW(w, L"%d lastError=%lu", (int)started, (unsigned long)GetLastError()); Log(w); }
  DWORD rc = 1;
  if (started)
  {
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    rc = code;
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
  }
  DeleteFileW(unarc);
  return (int)rc;
}