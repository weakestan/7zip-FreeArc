// FreeArcLib.h - C interface to the vendored FreeArc compression library.
//
// The FreeArc codec library (Compress/FreeArc/freearc) is a verbatim copy of the
// FreeArc-c compression core (GPLv2). This thin C++ bridge hides its headers
// (which define their own BYTE/UINT32/... types and Windows-specific code)
// from the rest of 7-Zip, so that the 7-Zip sources only ever see this plain
// C interface.
//
// All entry points are single-threaded and not reentrant (the FreeArc
// in-memory helpers use global cursors), which is fine for archive handling.

#ifndef ZIP7_INC_FREEARC_LIB_H
#define ZIP7_INC_FREEARC_LIB_H

#include <stddef.h>

#define FREEARC_LIB_OK          0
#define FREEARC_LIB_ERROR      (-1)

extern "C" {

// Streaming callbacks (used to avoid the 32-bit in-memory API limits).
// A read callback returns the number of bytes copied into `buf` (0 = EOF);
// a write callback returns the number of bytes consumed (negative = error).
typedef int (*FA_ReadFunc)(void *ctx, void *buf, int size);
typedef int (*FA_WriteFunc)(void *ctx, const void *buf, int size);

// Decompresses/compresses a whole block through the callbacks.  Returns 0 on
// success or a negative FreeArc error code.
int FreeArc_DecompressStream(const char *method,
    FA_ReadFunc readFunc, void *readCtx, FA_WriteFunc writeFunc, void *writeCtx);
int FreeArc_CompressStream(const char *method,
    FA_ReadFunc readFunc, void *readCtx, FA_WriteFunc writeFunc, void *writeCtx);

// Returns the number of decompressed bytes written to `out`, or a negative
// FreeArc error code (FREEARC_ERRCODE_*) on failure.
int FreeArc_DecompressMem(const char *method,
    const void *in, size_t inSize, void *out, size_t outSize);

// Returns the number of compressed bytes written to `out`, or a negative
// FreeArc error code on failure.
int FreeArc_CompressMem(const char *method,
    const void *in, size_t inSize, void *out, size_t outSize);

// Writes the canonical form of `method` (as FreeArc stores it in archives)
// into `out`. Returns 0 on success, negative otherwise.
int FreeArc_CanonizeMethod(const char *method, char *out, size_t outSize);

// Returns 1 if the method chain contains an encryption stage, 0 otherwise.
int FreeArc_IsEncryptedMethod(const char *method);

// Adds the decryption key (derived from `password`) to an encrypted method
// chain (e.g. "aes-256/ctr:n1000:r0:i...:s...:c..."), writing the result into
// `out`. Returns 0 on success, FREEARC_ERRCODE_BAD_COMPRESSED_DATA (-7) for a
// wrong password, or another negative error code.
int FreeArc_InjectPassword(const char *method, const char *password,
    char *out, size_t outSize);

// Creates a new encryption method string (with the :k key) for the given
// algorithm (empty = "aes-256/ctr") and password.
int FreeArc_GenerateEncryptionMethod(const char *algorithm, const char *password,
    char *out, size_t outSize);

// Removes the :k<key> part from a method chain (as stored in archives).
void FreeArc_HideEncryptionKeys(const char *method, char *out, size_t outSize);

// Returns 1 if the method chain can be parsed by the library, 0 otherwise.
int FreeArc_IsMethodSupported(const char *method);

// Decompression memory estimate in bytes (0 if the method is unknown).
unsigned long long FreeArc_GetDecompressionMem(const char *method);

// Human readable error text for a FreeArc error code.
const char *FreeArc_ErrorString(int code);

} // extern "C"

#endif
