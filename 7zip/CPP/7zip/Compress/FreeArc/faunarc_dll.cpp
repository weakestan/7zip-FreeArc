// faunarc.dll - optional dynamic wrapper around the FreeArc decoding core.
//
// The DLL exports a single C entry point that mirrors FreeArc_DecompressStream
// but takes plain C function pointers (the same callback signature the vendored
// library already uses).  7zz loads it at runtime when it is present next to the
// executable; otherwise it falls back to the statically linked copy.

#include "FreeArcLib.h"

#ifdef _WIN32
#define FA_DLL_EXPORT extern "C" __declspec(dllexport)
#else
#define FA_DLL_EXPORT extern "C" __attribute__((visibility("default")))
#endif

typedef int (*FA_CALLBACK_FN)(const char *what, void *buf, int size, void *aux);

FA_DLL_EXPORT int FA_DLL_DecompressStream(
    const char *method,
    FA_CALLBACK_FN readCb, void *readAux,
    FA_CALLBACK_FN writeCb, void *writeAux)
{
  return FreeArc_DecompressStream(method, readCb, readAux, writeCb, writeAux);
}

FA_DLL_EXPORT int FA_DLL_DecompressMem(
    const char *method,
    const void *in, int inSize,
    void *out, int outSize)
{
  return FreeArc_DecompressMem(method, in, inSize, out, outSize);
}

FA_DLL_EXPORT int FA_DLL_IsEncryptedMethod(const char *method)
{
  return FreeArc_IsEncryptedMethod(method) ? 1 : 0;
}

FA_DLL_EXPORT int FA_DLL_InjectPassword(
    const char *method, const char *password,
    char *out, int outSize)
{
  return FreeArc_InjectPassword(method, password, out, outSize);
}

#ifdef _WIN32
#include <windows.h>

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID)
{
  return TRUE;
}
#endif
