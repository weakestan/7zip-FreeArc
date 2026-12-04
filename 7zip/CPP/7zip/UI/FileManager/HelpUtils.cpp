// HelpUtils.cpp

#include "StdAfx.h"

#include "HelpUtils.h"

#if defined(UNDER_CE) || defined(__MINGW32_VERSION)

void ShowHelpWindow(LPCSTR)
{
}

#else

/* USE_EXTERNAL_HELP creates new help process window for each HtmlHelp() call.
   HtmlHelp() call uses one window. */

#if defined(__MINGW32_VERSION) /* || defined(Z7_OLD_WIN_SDK) */
#define USE_EXTERNAL_HELP
#endif

// MinGW-w64 has no htmlhelp import library (and htmlhelp.dll is not present on
// all systems), so the HtmlHelp entry point is loaded dynamically there.
#if defined(__MINGW32__) && !defined(__MINGW32_VERSION)
#define Z7_HELP_LOAD_DYNAMIC
#endif

// #define USE_EXTERNAL_HELP

#ifdef USE_EXTERNAL_HELP

#include "../../../Windows/ProcessUtils.h"
#include "../../../Windows/FileDir.h"
#include "../../../Windows/FileName.h"

#else
#ifndef Z7_HELP_LOAD_DYNAMIC
#include <HtmlHelp.h>
#endif
#endif

#include "../../../Common/StringConvert.h"

#include "../../../Windows/DLL.h"

#define kHelpFileName "7-zip.chm::/"

void ShowHelpWindow(LPCSTR topicFile)
{
  FString path = NWindows::NDLL::GetModuleDirPrefix();
  path += kHelpFileName;
  path += topicFile;
 #ifdef USE_EXTERNAL_HELP
  FString prog;

  #ifdef UNDER_CE
    prog = "\\Windows\\";
  #else
    if (!NWindows::NFile::NDir::GetWindowsDir(prog))
      return;
    NWindows::NFile::NName::NormalizeDirPathPrefix(prog);
  #endif
  prog += "hh.exe";

  UString params;
  params += '"';
  params += fs2us(path);
  params += '"';

  NWindows::CProcess process;
  const WRes wres = process.Create(fs2us(prog), params, NULL); // curDir);
  if (wres != 0)
  {
    /*
    HRESULT hres = HRESULT_FROM_WIN32(wres);
    ErrorMessageHRESULT(hres, imageName);
    return hres;
    */
  }
 #elif defined(Z7_HELP_LOAD_DYNAMIC)
  {
    // HH_DISPLAY_TOPIC = 0
    typedef HWND (WINAPI *Func_HtmlHelpW)(HWND, LPCWSTR, UINT, DWORD_PTR);
    static Func_HtmlHelpW s_HtmlHelp = NULL;
    static bool s_Tried = false;
    if (!s_Tried)
    {
      s_Tried = true;
      const wchar_t *dlls[] = { L"hhctrl.ocx", L"htmlhelp.dll" };
      for (unsigned i = 0; i < sizeof(dlls) / sizeof(dlls[0]); i++)
      {
        HMODULE h = ::LoadLibraryW(dlls[i]);
        if (h)
        {
          s_HtmlHelp = (Func_HtmlHelpW)::GetProcAddress(h, "HtmlHelpW");
          if (s_HtmlHelp)
            break;
          ::FreeLibrary(h);
        }
      }
    }
    if (s_HtmlHelp)
    {
      const UString wpath = fs2us(path);
      s_HtmlHelp(NULL, wpath.Ptr(), 0, 0);
    }
  }
 #else
  // HWND hwnd = NULL;
  HtmlHelp(NULL, GetSystemString(fs2us(path)), HH_DISPLAY_TOPIC, 0);
 #endif
}

#endif
