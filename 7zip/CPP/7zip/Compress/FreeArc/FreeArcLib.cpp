// FreeArcLib.cpp - bridge to the vendored FreeArc compression library.

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "FreeArcLib.h"

#include "freearc/WinCompat.h"
#include "freearc/Environment.h"
#include "freearc/Compression/Compression.h"

// Defined by FreeArc's front-end normally; the codec library references it.
FILE *g_logfile = NULL;

namespace {

void CopyMethod(const char *src, char *dst, size_t dstSize)
{
  if (dstSize == 0)
    return;
  if (!src)
    src = "";
  size_t len = strlen(src);
  if (len >= dstSize)
    len = dstSize - 1;
  memcpy(dst, src, len);
  dst[len] = 0;
}

// Memory cursors for MultiCompress (method chains "a+b+c").
struct MemCtx
{
  const unsigned char *in;
  size_t inLeft;
  unsigned char *out;
  size_t outLeft;
};

// Streaming callback context (see FreeArc_DecompressStream/CompressStream).
struct StreamCtx
{
  FA_ReadFunc readFunc;
  void *readCtx;
  FA_WriteFunc writeFunc;
  void *writeCtx;
};

int StreamCallback(const char *what, void *buf, int size, void *aux)
{
  StreamCtx *c = (StreamCtx *)aux;
  if (strcmp(what, "read") == 0)
    return c->readFunc ? c->readFunc(c->readCtx, buf, size) : 0;
  if (strcmp(what, "write") == 0)
    return c->writeFunc ? c->writeFunc(c->writeCtx, buf, size) : 0;
  return 0;
}

int MemCallback(const char *what, void *buf, int size, void *aux)
{
  MemCtx *c = (MemCtx *)aux;
  if (strcmp(what, "read") == 0)
  {
    int n = (int)(c->inLeft < (size_t)size ? c->inLeft : (size_t)size);
    memcpy(buf, c->in, n);
    c->in += n;
    c->inLeft -= n;
    return n;
  }
  if (strcmp(what, "write") == 0)
  {
    if ((size_t)size > c->outLeft)
      return FREEARC_ERRCODE_OUTBLOCK_TOO_SMALL;
    memcpy(c->out, buf, size);
    c->out += size;
    c->outLeft -= size;
    return size;
  }
  return 0;
}

} // namespace

extern "C" int FreeArc_DecompressStream(const char *method,
    FA_ReadFunc readFunc, void *readCtx, FA_WriteFunc writeFunc, void *writeCtx)
{
  if (!method || !readFunc || !writeFunc)
    return FREEARC_ERRCODE_GENERAL;
  char buf[MAX_METHOD_STRLEN];
  CopyMethod(method, buf, sizeof(buf));
  StreamCtx ctx;
  ctx.readFunc = readFunc;
  ctx.readCtx = readCtx;
  ctx.writeFunc = writeFunc;
  ctx.writeCtx = writeCtx;
  const int rc = strchr(buf, '+')
      ? MultiDecompress(buf, StreamCallback, &ctx)
      : Decompress(buf, StreamCallback, &ctx);
  return rc < 0 ? rc : 0;
}

extern "C" int FreeArc_CompressStream(const char *method,
    FA_ReadFunc readFunc, void *readCtx, FA_WriteFunc writeFunc, void *writeCtx)
{
  if (!method || !readFunc || !writeFunc)
    return FREEARC_ERRCODE_GENERAL;
  char buf[MAX_METHOD_STRLEN];
  CopyMethod(method, buf, sizeof(buf));
  StreamCtx ctx;
  ctx.readFunc = readFunc;
  ctx.readCtx = readCtx;
  ctx.writeFunc = writeFunc;
  ctx.writeCtx = writeCtx;
  const int rc = strchr(buf, '+')
      ? MultiCompress(buf, StreamCallback, &ctx)
      : Compress(buf, StreamCallback, &ctx);
  return rc < 0 ? rc : 0;
}

extern "C" int FreeArc_DecompressMem(const char *method,
    const void *in, size_t inSize, void *out, size_t outSize)
{
  if (!method || !in || !out)
    return FREEARC_ERRCODE_GENERAL;
  // FreeArc's in-memory API is int based.
  if (inSize > (size_t)0x7FFFFFF0 || outSize > (size_t)0x7FFFFFF0)
    return FREEARC_ERRCODE_NOT_ENOUGH_MEMORY;

  char buf[MAX_METHOD_STRLEN];
  CopyMethod(method, buf, sizeof(buf));
  return DecompressMem(buf, (void *)in, (int)inSize, out, (int)outSize);
}

extern "C" int FreeArc_CompressMem(const char *method,
    const void *in, size_t inSize, void *out, size_t outSize)
{
  if (!method || !in || !out)
    return FREEARC_ERRCODE_GENERAL;
  if (inSize > (size_t)0x7FFFFFF0 || outSize > (size_t)0x7FFFFFF0)
    return FREEARC_ERRCODE_NOT_ENOUGH_MEMORY;

  char buf[MAX_METHOD_STRLEN];
  CopyMethod(method, buf, sizeof(buf));
  // CompressMem() only understands a single method; chains ("a+b+c") have to
  // go through MultiCompress().  (DecompressMem() already has this logic.)
  if (strchr(buf, '+'))
  {
    MemCtx ctx;
    ctx.in = (const unsigned char *)in;
    ctx.inLeft = inSize;
    ctx.out = (unsigned char *)out;
    ctx.outLeft = outSize;
    const int rc = MultiCompress(buf, MemCallback, &ctx);
    if (rc < 0)
      return rc;
    // MultiCompress() returns a status code, not the number of bytes.
    return (int)(outSize - ctx.outLeft);
  }
  return CompressMem(buf, (void *)in, (int)inSize, out, (int)outSize);
}

extern "C" int FreeArc_CanonizeMethod(const char *method, char *out, size_t outSize)
{
  if (!method || !out || outSize == 0)
    return FREEARC_ERRCODE_GENERAL;
  char in[MAX_METHOD_STRLEN];
  char res[MAX_METHOD_STRLEN];
  CopyMethod(method, in, sizeof(in));
  res[0] = 0;
  const int rc = CanonizeCompressionMethod(in, res);
  if (rc < 0)
    return rc;
  CopyMethod(res, out, outSize);
  return 0;
}

extern "C" int FreeArc_IsMethodSupported(const char *method)
{
  if (!method)
    return 0;

  // A method can be a chain: "rep:64mb+exe+delta+lzma:16mb:normal:bt4:64".
  // Every stage has to be parseable for the whole chain to be decodable.
  char buf[MAX_METHOD_STRLEN];
  CopyMethod(method, buf, sizeof(buf));

  char *p = buf;
  for (;;)
  {
    char *plus = strchr(p, '+');
    if (plus)
      *plus = 0;

    char stage[MAX_METHOD_STRLEN];
    CopyMethod(p, stage, sizeof(stage));
    COMPRESSION_METHOD *m = ParseCompressionMethod(stage);
    if (!m)
      return 0;
    delete m;

    if (!plus)
      break;
    p = plus + 1;
  }
  return 1;
}

extern "C" int FreeArc_GenerateEncryptionMethod(const char *algorithm,
    const char *password, char *out, size_t outSize)
{
  if (!out || outSize == 0)
    return FREEARC_ERRCODE_GENERAL;
  char alg[MAX_METHOD_STRLEN];
  CopyMethod((algorithm && *algorithm) ? algorithm : "aes-256/ctr", alg, sizeof(alg));
  char p[MAX_METHOD_STRLEN];
  CopyMethod(password ? password : "", p, sizeof(p));
  char res[MAX_METHOD_STRLEN];
  res[0] = 0;
  const int rc = GenerateEncryptionMethod(alg, p, res);
  if (rc < 0)
    return rc;
  CopyMethod(res, out, outSize);
  return 0;
}

extern "C" void FreeArc_HideEncryptionKeys(const char *method, char *out, size_t outSize)
{
  if (!out || outSize == 0)
    return;
  char m[MAX_METHOD_STRLEN];
  CopyMethod(method, m, sizeof(m));
  char res[MAX_METHOD_STRLEN];
  res[0] = 0;
  HideEncryptionKeys(m, res);
  CopyMethod(res, out, outSize);
}

extern "C" int FreeArc_IsEncryptedMethod(const char *method)
{
  if (!method)
    return 0;
  char buf[MAX_METHOD_STRLEN];
  CopyMethod(method, buf, sizeof(buf));
  return compressorIsEncrypted(buf) ? 1 : 0;
}

extern "C" int FreeArc_InjectPassword(const char *method, const char *password,
    char *out, size_t outSize)
{
  if (!method || !out || outSize == 0)
    return FREEARC_ERRCODE_GENERAL;
  char m[MAX_METHOD_STRLEN];
  CopyMethod(method, m, sizeof(m));
  char p[MAX_METHOD_STRLEN];
  CopyMethod(password ? password : "", p, sizeof(p));
  char res[MAX_METHOD_STRLEN];
  res[0] = 0;
  const int rc = ApplyPasswordToCompressor(m, password ? p : NULL, res);
  if (rc < 0)
    return rc;
  CopyMethod(res, out, outSize);
  return 0;
}

extern "C" unsigned long long FreeArc_GetDecompressionMem(const char *method)
{
  if (!method)
    return 0;
  char buf[MAX_METHOD_STRLEN];
  CopyMethod(method, buf, sizeof(buf));
  uint64 mem = GetDecompressionMem64(buf);
  if ((int64)mem < 0)
    return 0;
  return (unsigned long long)mem;
}

extern "C" const char *FreeArc_ErrorString(int code)
{
  switch (code)
  {
    case FREEARC_ERRCODE_GENERAL:            return "general compression error";
    case FREEARC_ERRCODE_INVALID_COMPRESSOR: return "unsupported/invalid compression method";
    case FREEARC_ERRCODE_ONLY_DECOMPRESS:    return "compression method is decompress-only";
    case FREEARC_ERRCODE_OUTBLOCK_TOO_SMALL: return "output buffer is too small";
    case FREEARC_ERRCODE_NOT_ENOUGH_MEMORY:  return "not enough memory";
    case FREEARC_ERRCODE_READ:               return "read error";
    case FREEARC_ERRCODE_BAD_COMPRESSED_DATA:return "corrupt compressed data";
    case FREEARC_ERRCODE_NOT_IMPLEMENTED:    return "not implemented";
    case FREEARC_ERRCODE_NO_MORE_DATA_REQUIRED: return "no more data required";
    case FREEARC_ERRCODE_OPERATION_TERMINATED:  return "operation terminated";
    case FREEARC_ERRCODE_WRITE:              return "write error";
  }
  return "unknown error";
}
