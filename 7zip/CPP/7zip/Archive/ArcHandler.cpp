// ArcHandler.cpp
//
// FreeArc (.arc) archive support for 7-Zip.
//
// Container layout:
//   archive = [SFX stub] HEADER_BLOCK DATA_BLOCK* DIR_BLOCK FOOTER_BLOCK footer_descriptor
//
// Every control block (HEADER/DIR/FOOTER) is followed by a "local descriptor"
// holding the block type, compressor string, sizes and CRC32 values.  Data
// blocks are described by the DIRECTORY block and are not followed by a
// descriptor.
//
// All numbers in control blocks are stored in FreeArc's variable-length
// 1..9 byte encoding.  The container layer in this file is original code
// written for 7-Zip.  The codec layer ("storing", "lzma:...",
// "rep:...+exe+delta+lzma:...", ...) is done by the vendored FreeArc
// compression library (CPP/7zip/Compress/FreeArc, GPLv2), which is the
// reference implementation of the same algorithms.

#include "StdAfx.h"

#include <stdlib.h>
#include <stdio.h>
#include <vector>

#include "../../../C/7zCrc.h"
#include "../../../C/CpuArch.h"

#include "../../Common/ComTry.h"
#include "../../Common/IntToString.h"
#include "../../Common/MyBuffer.h"
#include "../../Common/StringConvert.h"

#include "../../Windows/PropVariant.h"
#include "../../Windows/Synchronization.h"
#include "../../Windows/Thread.h"
#include "../../Windows/TimeUtils.h"

#include "Common/HandlerOut.h"
#include "../Common/MethodProps.h"
#include "../Common/ProgressUtils.h"
#include "../Common/RegisterArc.h"
#include "../Common/StreamObjects.h"
#include "../Common/StreamUtils.h"

#include "../Compress/FreeArc/FreeArcLib.h"
#include "../Compress/LzmaEncoder.h"
#include "../IPassword.h"

using namespace NWindows;

namespace NArchive {
namespace NArc {

static const UInt32 kSignature = 0x01437241;   // "ArC\1" in little endian
static const unsigned kMaxDescriptorSize = 4096;
static const unsigned kMaxMethodStrLen = 2048; // FreeArc MAX_METHOD_STRLEN
static const UInt32 kArchiveVersion = 0x09050000; // make4byte(0,0,5,9)

enum EBlockType
{
  kBlock_Descr = 0,
  kBlock_Header = 1,
  kBlock_Data = 2,
  kBlock_Dir = 3,
  kBlock_Footer = 4,
  kBlock_Recovery = 5
};

static const UInt64 kDefaultSolidBlockSize = (UInt64)512 << 20;

static const char *kDefaultDirMethod = "lzma:1mb:normal:bt4:32";
static const char *kStoreMethod = "storing";

//////////////////////////////////////////////////////////////////////////
// byte cursor (reading control blocks)

class CCursor
{
public:
  const Byte *_p;
  const Byte *_end;
  bool Error;

  CCursor(const Byte *data, size_t size): _p(data), _end(data ? data + size : data), Error(false) {}

  bool Eof() const { return _p >= _end; }
  size_t Remaining() const { return (size_t)(_end - _p); }

  Byte ReadByte()
  {
    if (_p >= _end) { Error = true; return 0; }
    return *_p++;
  }

  UInt32 ReadUInt32()
  {
    if ((size_t)(_end - _p) < 4) { Error = true; return 0; }
    const UInt32 v = GetUi32(_p);
    _p += 4;
    return v;
  }

  UInt64 ReadNumber()
  {
    if (_p >= _end) { Error = true; return 0; }
    const Byte b0 = _p[0];
    if ((b0 & 1) == 0)
    {
      _p += 1;
      return (UInt64)(b0 >> 1);
    }
    if ((size_t)(_end - _p) < 2) { Error = true; return 0; }
    if ((b0 & 3) == 1)
    {
      const UInt32 v = (UInt32)b0 | ((UInt32)_p[1] << 8);
      _p += 2;
      return (UInt64)(v >> 2);
    }
    if ((size_t)(_end - _p) < 4) { Error = true; return 0; }
    if ((b0 & 7) == 3)
    {
      const UInt32 v = (UInt32)b0 | ((UInt32)_p[1] << 8) | ((UInt32)_p[2] << 16);
      _p += 3;
      return (UInt64)(v >> 3);
    }
    if ((b0 & 15) == 7)
    {
      const UInt32 v = (UInt32)b0 | ((UInt32)_p[1] << 8) | ((UInt32)_p[2] << 16) | ((UInt32)_p[3] << 24);
      _p += 4;
      return (UInt64)v >> 4;
    }
    if ((size_t)(_end - _p) < 8) { Error = true; return 0; }
    UInt64 v = GetUi64(_p);
    if ((b0 & 31) == 15) { _p += 5; return (v & (((UInt64)1 << 40) - 1)) >> 5; }
    if ((b0 & 63) == 31) { _p += 6; return (v & (((UInt64)1 << 48) - 1)) >> 6; }
    if ((b0 & 127) == 63) { _p += 7; return (v & (((UInt64)1 << 56) - 1)) >> 7; }
    if (b0 == 127) { _p += 8; return v >> 8; }
    // 9-byte form: 0xFF marker followed by 8 raw bytes
    _p += 1;
    if ((size_t)(_end - _p) < 8) { Error = true; return 0; }
    v = GetUi64(_p);
    _p += 8;
    return v;
  }

  bool ReadString(AString &s)
  {
    const Byte *q = _p;
    while (q < _end && *q != 0)
      q++;
    if (q >= _end) { Error = true; s.Empty(); return false; }
    s.SetFrom((const char *)_p, (unsigned)(q - _p));
    _p = q + 1;
    return true;
  }
};

//////////////////////////////////////////////////////////////////////////
// byte writer (creating control blocks)

class CByteWriter
{
public:
  std::vector<Byte> Buf;

  void WriteByte(Byte b) { Buf.push_back(b); }

  void WriteUInt32(UInt32 v)
  {
    Byte b[4];
    SetUi32(b, v);
    Buf.insert(Buf.end(), b, b + 4);
  }

  void WriteNumber(UInt64 x)
  {
    Byte b[9];
    unsigned n;
    if (x < ((UInt64)1 << 7))
    {
      SetUi32(b, (UInt32)(x << 1));
      n = 1;
    }
    else if (x < ((UInt64)1 << 14))
    {
      SetUi32(b, (UInt32)((x << 2) | 1));
      n = 2;
    }
    else if (x < ((UInt64)1 << 21))
    {
      SetUi32(b, (UInt32)((x << 3) | 3));
      n = 3;
    }
    else if (x < ((UInt64)1 << 28))
    {
      SetUi32(b, (UInt32)((x << 4) | 7));
      n = 4;
    }
    else if (x < ((UInt64)1 << 35))
    {
      SetUi64(b, (x << 5) | 15);
      n = 5;
    }
    else if (x < ((UInt64)1 << 42))
    {
      SetUi64(b, (x << 6) | 31);
      n = 6;
    }
    else if (x < ((UInt64)1 << 49))
    {
      SetUi64(b, (x << 7) | 63);
      n = 7;
    }
    else if (x < ((UInt64)1 << 56))
    {
      SetUi64(b, (x << 8) | 127);
      n = 8;
    }
    else
    {
      b[0] = 0xFF;
      SetUi64(b + 1, x);
      n = 9;
    }
    Buf.insert(Buf.end(), b, b + n);
  }

  void WriteString(const char *s)
  {
    if (!s)
      s = "";
    const size_t len = strlen(s);
    Buf.insert(Buf.end(), (const Byte *)s, (const Byte *)s + len);
    Buf.push_back(0);
  }

  void WriteRaw(const std::vector<Byte> &v)
  {
    if (!v.empty())
      Buf.insert(Buf.end(), v.begin(), v.end());
  }
};

//////////////////////////////////////////////////////////////////////////
// method helpers

static bool IsStoringMethod(const AString &method)
{
  return method.IsEqualTo(kStoreMethod) || method.IsEqualTo("copy") || method.IsEqualTo("store");
}

// FreeArc wraps encrypted blocks with a cipher in the method chain, for
// example "rep:...+lzma:...+aes-256/ctr:n1000:r0:i...:s...:c...".
static bool IsEncryptedMethod(const AString &method)
{
  if (method.IsEmpty())
    return false;
  if (FreeArc_IsEncryptedMethod(method))
    return true;
  // Fallback for chains that the library cannot parse (e.g. an unknown codec
  // combined with a cipher): recognize the cipher spelling.
  AString m (method);
  m.MakeLower_Ascii();
  return m.Find("aes-") >= 0
      || m.Find("blowfish-") >= 0
      || m.Find("serpent-") >= 0
      || m.Find("twofish-") >= 0
      || m.Find("/ctr:") >= 0
      || m.Find("/cfb:") >= 0;
}

// Asks the 7-Zip callback (open/extract) for a password.
static bool GetPasswordFromCallback(IUnknown *callback, AString &password)
{
  password.Empty();
  if (!callback)
    return false;
  CMyComPtr<ICryptoGetTextPassword> getTextPassword;
  if (callback->QueryInterface(IID_ICryptoGetTextPassword,
      (void **)&getTextPassword) != S_OK)
    return false;
  if (!getTextPassword)
    return false;
  CMyComBSTR_Wipe bstr;
  if (getTextPassword->CryptoGetTextPassword(&bstr) != S_OK)
    return false;
  if (!bstr)
    return false;
  password = UnicodeStringToMultiByte((const wchar_t *)bstr, CP_ACP);
  return true;
}

struct CMemReadCtx
{
  const Byte *Data;
  size_t Size;
  size_t Pos;
};

struct CMemWriteCtx
{
  Byte *Data;
  size_t Size;
  size_t Pos;
};

static int FA_MemRead(void *ctx, void *buf, int size)
{
  CMemReadCtx *c = (CMemReadCtx *)ctx;
  size_t left = c->Size - c->Pos;
  size_t n = (left < (size_t)size) ? left : (size_t)size;
  if (n != 0)
    memcpy(buf, c->Data + c->Pos, n);
  c->Pos += n;
  return (int)n;
}

static int FA_MemWrite(void *ctx, const void *buf, int size)
{
  CMemWriteCtx *c = (CMemWriteCtx *)ctx;
  if ((size_t)size > c->Size - c->Pos)
    return -1;
  if (size != 0)
    memcpy(c->Data + c->Pos, buf, (size_t)size);
  c->Pos += (size_t)size;
  return size;
}

static HRESULT DecompressBuffer(const AString &method,
    const Byte *in, size_t inSize, size_t outSize, std::vector<Byte> &out, bool useStream)
{
  out.clear();
  if (outSize == 0)
    return S_OK;
  if (IsStoringMethod(method))
  {
    if (inSize != outSize)
      return S_FALSE;
    out.assign(in, in + inSize);
    return S_OK;
  }

  out.resize(outSize);

  // Control blocks (HEADER/DIR/FOOTER) are decoded through the in-memory API,
  // exactly like the reference implementation (unarc).  Data blocks are decoded
  // through the streaming API, which is what unarc uses for them (required for
  // chains such as "rep+4x4:tor" and "rep+exe+delta+4x4:lzma").
  if (!useStream && inSize <= (size_t)0x7FFFFFFF && outSize <= (size_t)0x7FFFFFFF)
  {
    const int rc2 = FreeArc_DecompressMem(method, in, inSize, &out[0], outSize);
    if (rc2 < 0 || (size_t)rc2 != outSize)
    {
      out.clear();
      return S_FALSE;
    }
    return S_OK;
  }

  CMemReadCtx rc;
  rc.Data = in;
  rc.Size = inSize;
  rc.Pos = 0;
  CMemWriteCtx wc;
  wc.Data = &out[0];
  wc.Size = outSize;
  wc.Pos = 0;
  const int rc2 = FreeArc_DecompressStream(method, FA_MemRead, &rc, FA_MemWrite, &wc);
  if (rc2 < 0 || wc.Pos != outSize)
  {
    out.clear();
    return S_FALSE;
  }
  return S_OK;
}

//////////////////////////////////////////////////////////////////////////
// LZMA encoding helper (7-Zip's encoder produces the raw LZMA1 stream with
// an end marker that FreeArc stores in .arc archives)

struct CLzmaMethodParams
{
  UInt32 Dict;
  UInt32 FastBytes;
  UInt32 Algo;
};

static bool ParseMemSize(const AString &s, unsigned start, UInt32 &res)
{
  if (start >= s.Len())
    return false;
  const char *p = (const char *)s + start;
  char *end = NULL;
  const unsigned long long v = strtoull(p, &end, 10);
  if (end == p)
    return false;
  AString suffix;
  suffix.SetFrom(end, (unsigned)strlen(end));
  suffix.MakeLower_Ascii();
  unsigned long long mul = 1;
  if (suffix.IsEmpty())
    mul = 1;
  else if (suffix.IsEqualTo("k") || suffix.IsEqualTo("kb"))
    mul = 1024;
  else if (suffix.IsEqualTo("m") || suffix.IsEqualTo("mb"))
    mul = 1024 * 1024;
  else if (suffix.IsEqualTo("g") || suffix.IsEqualTo("gb"))
    mul = (unsigned long long)1024 * 1024 * 1024;
  else
    return false;
  const unsigned long long total = v * mul;
  if (total == 0)
    return false;
  res = (UInt32)(total > 0xFFFFFFFF ? 0xFFFFFFFF : total);
  return true;
}

static CLzmaMethodParams GetLzmaParams(const AString &method)
{
  CLzmaMethodParams p;
  p.Dict = 16 << 20;
  p.FastBytes = 64;
  p.Algo = 1;

  // method = "lzma[:dict][:level][:mf][:fb][:mc][:pb][:lc][:lp]"
  unsigned pos = 0;
  const int colon = method.Find(":");
  if (colon >= 0)
    pos = (unsigned)colon + 1;
  while (pos <= method.Len())
  {
    const int next = method.Find(":", (int)pos);
    AString token;
    if (next < 0) token.SetFrom(method.Ptr(pos), method.Len() - pos);
    else token = method.Mid(pos, (unsigned)next - pos);
    pos = (next < 0) ? method.Len() + 1 : (unsigned)next + 1;
    if (token.IsEmpty())
      continue;
    AString t (token);
    t.MakeLower_Ascii();

    UInt32 v = 0;
    if (t[0] == 'd' && ParseMemSize(t, 1, v))
    {
      p.Dict = v;
      continue;
    }
    if (t.IsPrefixedBy("pb") || t.IsPrefixedBy("lc") || t.IsPrefixedBy("lp") ||
        t.IsPrefixedBy("mc") || t.IsPrefixedBy("h"))
      continue;
    if (t.IsEqualTo("fastest")) { p.Algo = 0; p.FastBytes = 32; continue; }
    if (t.IsEqualTo("fast")) { p.Algo = 0; p.FastBytes = 32; continue; }
    if (t.IsEqualTo("normal")) { p.Algo = 1; p.FastBytes = 32; continue; }
    if (t.IsEqualTo("max")) { p.Algo = 1; p.FastBytes = 128; continue; }
    if (t.IsEqualTo("ultra")) { p.Algo = 1; p.FastBytes = 128; continue; }
    if (t.IsPrefixedBy("bt") || t.IsPrefixedBy("hc") || t.IsPrefixedBy("ht") ||
        t.IsPrefixedBy("a"))
      continue;
    if (ParseMemSize(t, 0, v))
    {
      p.Dict = v;
      continue;
    }
    // plain integer -> fast bytes
    const char *q = (const char *)t;
    char *e = NULL;
    const unsigned long n = strtoul(q, &e, 10);
    if (e != q && *e == 0 && n > 0)
    {
      p.FastBytes = (UInt32)(n > 273 ? 273 : n);
      continue;
    }
  }

  if (p.Dict < (1 << 12))
    p.Dict = (1 << 12);
  if (p.FastBytes < 5)
    p.FastBytes = 5;
  if (p.FastBytes > 273)
    p.FastBytes = 273;
  return p;
}

static HRESULT SetLzmaEncoderProps(NCompress::NLzma::CEncoder *enc, const CLzmaMethodParams &p)
{
  PROPID ids[6];
  NCOM::CPropVariant vals[6];
  unsigned n = 0;
  ids[n] = (PROPID)NCoderPropID::kDictionarySize; vals[n++] = p.Dict;
  ids[n] = (PROPID)NCoderPropID::kNumFastBytes;   vals[n++] = p.FastBytes;
  ids[n] = (PROPID)NCoderPropID::kAlgorithm;      vals[n++] = p.Algo;
  ids[n] = (PROPID)NCoderPropID::kEndMarker;      vals[n++] = true;
  ids[n] = (PROPID)NCoderPropID::kNumThreads;     vals[n++] = (UInt32)1;
  return enc->SetCoderProperties(ids, vals, n);
}

class CMemOutStream Z7_final:
  public ISequentialOutStream,
  public CMyUnknownImp
{
  Z7_COM_UNKNOWN_IMP_1(ISequentialOutStream)
  Z7_IFACE_COM7_IMP(ISequentialOutStream)
public:
  std::vector<Byte> Data;
};

Z7_COM7F_IMF(CMemOutStream::Write(const void *data, UInt32 size, UInt32 *processedSize))
{
  if (size != 0)
    Data.insert(Data.end(), (const Byte *)data, (const Byte *)data + size);
  if (processedSize)
    *processedSize = size;
  return S_OK;
}

class CCountingOutStream Z7_final:
  public ISequentialOutStream,
  public CMyUnknownImp
{
  Z7_COM_UNKNOWN_IMP_1(ISequentialOutStream)
  Z7_IFACE_COM7_IMP(ISequentialOutStream)
public:
  CMyComPtr<ISequentialOutStream> Stream;
  UInt64 Count;
  CCountingOutStream(): Count(0) {}
};

Z7_COM7F_IMF(CCountingOutStream::Write(const void *data, UInt32 size, UInt32 *processedSize))
{
  UInt32 processed = 0;
  const HRESULT res = Stream->Write(data, size, &processed);
  Count += processed;
  if (processedSize)
    *processedSize = processed;
  return res;
}

static HRESULT CompressLzmaMem(const AString &method,
    const Byte *in, size_t inSize, std::vector<Byte> &out)
{
  out.clear();
  if (inSize == 0)
    return S_OK;

  const CLzmaMethodParams p = GetLzmaParams(method);
  CMyComPtr<ICompressCoder> coder = new NCompress::NLzma::CEncoder;
  RINOK(SetLzmaEncoderProps((NCompress::NLzma::CEncoder *)(ICompressCoder *)coder, p))

  CMyComPtr<ISequentialInStream> inStream;
  Create_BufInStream_WithReference(in, inSize, NULL, &inStream);
  CMemOutStream *memOut = new CMemOutStream;
  CMyComPtr<ISequentialOutStream> outStream = memOut;
  RINOK(coder->Code(inStream, outStream, NULL, NULL, NULL))
  out = memOut->Data;
  return S_OK;
}

static HRESULT CompressBuffer(const AString &method,
    const Byte *in, size_t inSize, std::vector<Byte> &out)
{
  out.clear();
  if (inSize == 0)
    return S_OK;
  if (IsStoringMethod(method))
  {
    out.assign(in, in + inSize);
    return S_OK;
  }

  // Use the vendored FreeArc encoder library so that archives are produced
  // with exactly the same method chains (rep/exe/delta/lzma/...) that FreeArc
  // itself uses.  This gives the same compression ratio as arc.exe -mX.
  if (!FreeArc_IsMethodSupported(method))
    return E_NOTIMPL;

  size_t capacity = inSize + (inSize >> 2) + 65536;
  for (unsigned attempt = 0; attempt < 3; attempt++)
  {
    out.resize(capacity);
    const int rc = FreeArc_CompressMem(method, in, inSize, &out[0], capacity);
    if (rc >= 0)
    {
      out.resize((size_t)rc);
      return S_OK;
    }
    if (rc != -4) // FREEARC_ERRCODE_OUTBLOCK_TOO_SMALL
    {
      out.clear();
      return S_FALSE;
    }
    capacity += capacity / 2 + 65536;
  }
  out.clear();
  return S_FALSE;
}

//////////////////////////////////////////////////////////////////////////
// archive structures

struct CBlock
{
  UInt32 Type;
  AString Method;
  UInt64 Pos;
  UInt64 OrigSize;
  UInt64 CompSize;
  UInt32 Crc;
};

struct CDataBlock
{
  AString Method;
  UInt64 Pos;
  UInt64 OrigSize;
  UInt64 CompSize;
};

struct CItem
{
  UString Path;
  UInt64 Size;
  UInt32 Time;
  UInt32 Crc;
  UInt32 Mode;
  bool ModeDefined;
  bool IsDir;
  UString SymLink;
  int BlockIndex;
  UInt64 Offset;
};

static UString AStringToUnicode(const AString &s)
{
  return MultiByteToUnicodeString(s, CP_ACP);
}

static bool IsUtf8(const AString &s)
{
  const Byte *p = (const Byte *)(const char *)s;
  const Byte *end = p + s.Len();
  while (p < end)
  {
    const Byte c = *p;
    if (c < 0x80) { p++; continue; }
    unsigned n;
    if ((c & 0xE0) == 0xC0) { n = 1; if (c < 0xC2) return false; }
    else if ((c & 0xF0) == 0xE0) n = 2;
    else if ((c & 0xF8) == 0xF0) n = 3;
    else return false;
    p++;
    for (unsigned i = 0; i < n; i++)
    {
      if (p >= end || (*p & 0xC0) != 0x80)
        return false;
      p++;
    }
  }
  return true;
}

static UString ConvertArcPath(const AString &s)
{
  UString u;
  if (s.IsEmpty())
    return u;

  bool hasHigh = false;
  for (unsigned i = 0; i < s.Len(); i++)
    if ((Byte)s[i] >= 0x80)
      hasHigh = true;

  if (hasHigh && IsUtf8(s))
    u = MultiByteToUnicodeString(s, CP_UTF8);
  else
    u = MultiByteToUnicodeString(s, CP_ACP);

  UString res;
  for (unsigned i = 0; i < u.Len(); i++)
  {
    wchar_t c = u[i];
    if (c == L'/' || c == L'\\')
      c = WCHAR_PATH_SEPARATOR;
    res += c;
  }
  return res;
}

//////////////////////////////////////////////////////////////////////////
// CHandler

Z7_CLASS_IMP_CHandler_IInArchive_3(
  IInArchiveGetStream,
  IOutArchive,
  ISetProperties
)
  CObjectVector<CItem> _items;
  CObjectVector<CDataBlock> _blocks;
  CObjectVector<CBlock> _controlBlocks;

  CMyComPtr<IInStream> _stream;
  UInt64 _fileSize;
  UInt64 _sfxSize;
  UInt64 _headersSize;
  UString _comment;
  AString _errorMessage;
  AString _missingMethods;

  int _cacheBlock;
  std::vector<Byte> _cacheBuf;

  bool _encryptedHeaders;      // headers could not be decrypted (error state)
  bool _hasEncryptedHeaders;   // the archive header is encrypted (info flag)
  bool _encryptedData;
  AString _encryptedMethod;
  AString _password;           // password from the 7-Zip callbacks

  // Creation-time encryption options
  AString _hpPassword;         // password for -hp (headers)
  AString _encAlgorithm;       // e.g. "aes-256/ctr"
  bool _hpSameAsDataPassword;

  UInt32 _level;
  AString _method;
  UInt64 _solidBlockSize;   // 0 = one block per file, ~0 = single block

public:
  CHandler(): _fileSize(0), _sfxSize(0), _headersSize(0), _cacheBlock(-1),
      _encryptedHeaders(false), _hasEncryptedHeaders(false), _encryptedData(false),
      _hpSameAsDataPassword(false),
      _level((UInt32)(Int32)-1), _solidBlockSize(kDefaultSolidBlockSize) {}

  HRESULT Open2(IInStream *stream, UInt64 fileSize, IArchiveOpenCallback *openCallback);
  HRESULT ParseDirBlock(const Byte *data, size_t size, UInt64 dirPos);
  HRESULT DecodeBlock(const CBlock &b, std::vector<Byte> &out);
  HRESULT GetBlockData(int blockIndex, const Byte **data, size_t *size);
  void AddMissingMethod(const AString &method);
public:
  // Used when an archive is updated: copies data of an existing item.
  HRESULT ReadOldItemData(UInt32 index, UInt64 offset, void *data, size_t size);
private:
  HRESULT WriteArchive(ISequentialOutStream *outStream, UInt32 numItems,
      IArchiveUpdateCallback *callback);
};

void CHandler::AddMissingMethod(const AString &method)
{
  if (_missingMethods.Find(method) >= 0)
    return;
  if (!_missingMethods.IsEmpty())
    _missingMethods.Add_Space();
  _missingMethods += method;
}

HRESULT CHandler::DecodeBlock(const CBlock &b, std::vector<Byte> &out)
{
  out.clear();
  if (b.CompSize == 0)
    return S_OK;
  if (b.OrigSize > ((UInt64)1 << 40) || b.CompSize > ((UInt64)1 << 40))
  {
    _errorMessage = "FreeArc block is too large";
    return E_OUTOFMEMORY;
  }
  if (b.CompSize > _fileSize || b.Pos > _fileSize - b.CompSize)
  {
    _errorMessage = "FreeArc block is outside of the archive";
    return S_FALSE;
  }

  std::vector<Byte> comp((size_t)b.CompSize);
  RINOK(InStream_SeekSet(_stream, b.Pos))
  RINOK(ReadStream_FALSE(_stream, &comp[0], comp.size()))

  AString method = b.Method;
  if (IsEncryptedMethod(method))
  {
    if (_password.IsEmpty())
    {
      _errorMessage = "Encrypted FreeArc block: password is required";
      return E_NOTIMPL;
    }
    char resolved[kMaxMethodStrLen];
    const int prc = FreeArc_InjectPassword(method, _password, resolved, sizeof(resolved));
    if (prc < 0)
    {
      _errorMessage = "Wrong password";
      return S_FALSE;
    }
    method = resolved;
  }

  if (IsStoringMethod(method))
  {
    if (b.CompSize != b.OrigSize)
    {
      _errorMessage = "Stored FreeArc block has wrong size";
      return S_FALSE;
    }
    out.swap(comp);
  }
  else
  {
    if (!FreeArc_IsMethodSupported(method))
    {
      AddMissingMethod(b.Method);
      _errorMessage = "Unsupported compression method: ";
      _errorMessage += b.Method;
      return E_NOTIMPL;
    }
    HRESULT hres = DecompressBuffer(method, &comp[0], comp.size(), (size_t)b.OrigSize, out, false);
    if (hres != S_OK)
    {
      _errorMessage = "Can not decompress FreeArc block (method ";
      _errorMessage += b.Method;
      _errorMessage += ")";
      return hres;
    }
  }

  if (CrcCalc(out.empty() ? NULL : &out[0], (UInt32)out.size()) != b.Crc)
  {
    _errorMessage = "FreeArc block CRC mismatch";
    return S_FALSE;
  }
  return S_OK;
}

HRESULT CHandler::GetBlockData(int blockIndex, const Byte **data, size_t *size)
{
  if (blockIndex < 0 || blockIndex >= (int)_blocks.Size())
    return E_FAIL;

  if (_cacheBlock != blockIndex)
  {
    const CDataBlock &db = _blocks[(unsigned)blockIndex];
    std::vector<Byte> out;

    if (db.CompSize != 0 && db.OrigSize != 0)
    {
      if (db.OrigSize > ((UInt64)1 << 40) || db.CompSize > ((UInt64)1 << 40))
      {
        _errorMessage = "FreeArc data block is too large";
        return E_OUTOFMEMORY;
      }
      if (db.CompSize > _fileSize || db.Pos > _fileSize - db.CompSize)
      {
        _errorMessage = "FreeArc data block is outside of the archive";
        return S_FALSE;
      }
      AString method = db.Method;
      if (IsEncryptedMethod(method))
      {
        if (_password.IsEmpty())
        {
          _errorMessage = "Encrypted FreeArc block: password is required";
          return E_NOTIMPL;
        }
        char resolved[kMaxMethodStrLen];
        const int prc = FreeArc_InjectPassword(method, _password, resolved, sizeof(resolved));
        if (prc < 0)
        {
          _errorMessage = "Wrong password";
          return S_FALSE;
        }
        method = resolved;
      }
      if (!IsStoringMethod(method) && !FreeArc_IsMethodSupported(method))
      {
        AddMissingMethod(db.Method);
        _errorMessage = "Unsupported compression method: ";
        _errorMessage += db.Method;
        return E_NOTIMPL;
      }
      std::vector<Byte> comp((size_t)db.CompSize);
      RINOK(InStream_SeekSet(_stream, db.Pos))
      RINOK(ReadStream_FALSE(_stream, &comp[0], comp.size()))
      RINOK(DecompressBuffer(method, &comp[0], comp.size(), (size_t)db.OrigSize, out, true))
    }

    _cacheBuf.swap(out);
    _cacheBlock = blockIndex;
  }

  *data = _cacheBuf.empty() ? NULL : &_cacheBuf[0];
  *size = _cacheBuf.size();
  return S_OK;
}

HRESULT CHandler::ReadOldItemData(UInt32 index, UInt64 offset, void *data, size_t size)
{
  if (index >= _items.Size())
    return S_FALSE;
  const CItem &item = _items[index];

  const Byte *block = NULL;
  size_t blockSize = 0;
  RINOK(GetBlockData(item.BlockIndex, &block, &blockSize))
  if (item.Offset > blockSize || offset > item.Size || size > item.Size - offset)
    return S_FALSE;
  if (item.Offset + offset > blockSize || size > blockSize - (size_t)(item.Offset + offset))
    return S_FALSE;
  memcpy(data, block + item.Offset + (size_t)offset, size);
  return S_OK;
}

HRESULT CHandler::Open2(IInStream *stream, UInt64 fileSize, IArchiveOpenCallback *openCallback)
{
  RINOK(InStream_AtBegin_GetSize(stream, fileSize))
  _stream = stream;
  _fileSize = fileSize;

  if (fileSize < 32)
    return S_FALSE;

  const size_t tailSize = (size_t)(fileSize < kMaxDescriptorSize ? fileSize : kMaxDescriptorSize);
  CByteBuffer tail;
  tail.Alloc(tailSize);
  RINOK(InStream_SeekSet(stream, fileSize - tailSize))
  RINOK(ReadStream_FALSE(stream, tail, tailSize))

  // Search backwards for the footer signature.
  long long descrPos = -1;
  for (long long i = (long long)tailSize - 4; i >= 0; i--)
    if (GetUi32(tail.ConstData() + i) == kSignature)
    {
      descrPos = i;
      break;
    }
  if (descrPos < 0)
    return S_FALSE;

  const UInt64 descriptorAbsPos = fileSize - tailSize + (UInt64)descrPos;
  const size_t descrLen = (size_t)(fileSize - descriptorAbsPos);
  if (descrLen < 13)
    return S_FALSE;
  const Byte *descrData = tail.ConstData() + descrPos;
  if (CrcCalc(descrData, (UInt32)(descrLen - 4)) != GetUi32(descrData + descrLen - 4))
    return S_FALSE;

  CCursor dc(descrData, descrLen - 4);
  if (dc.ReadUInt32() != kSignature)
    return S_FALSE;

  CBlock footer;
  footer.Type = (UInt32)dc.ReadNumber();
  if (!dc.ReadString(footer.Method))
    return S_FALSE;
  footer.OrigSize = dc.ReadNumber();
  footer.CompSize = dc.ReadNumber();
  footer.Crc = dc.ReadUInt32();
  if (dc.Error || footer.Type != kBlock_Footer)
    return S_FALSE;
  if (footer.CompSize == 0 || footer.CompSize > descriptorAbsPos)
    return S_FALSE;
  footer.Pos = descriptorAbsPos - footer.CompSize;

  if (IsEncryptedMethod(footer.Method))
  {
    // The header of the archive is encrypted: ask the open callback for the
    // password.  Without a password the archive stays "open" (empty) so that
    // 7-Zip can report the proper "encrypted archive" error instead of
    // "is not an archive".
    _hasEncryptedHeaders = true;
    _encryptedMethod = footer.Method;
    if (_password.IsEmpty())
      GetPasswordFromCallback(openCallback, _password);
    if (_password.IsEmpty())
    {
      _encryptedHeaders = true;
      _errorMessage = "Encrypted FreeArc archive: password is required";
      return S_OK;
    }
  }

  std::vector<Byte> footerData;
  {
    const HRESULT hres = DecodeBlock(footer, footerData);
    if (hres != S_OK)
    {
      if (IsEncryptedMethod(footer.Method))
      {
        _encryptedHeaders = true;
        _errorMessage = "Wrong password (encrypted FreeArc header)";
        return S_OK;
      }
      return S_FALSE;
    }
  }

  // Parse the footer.
  CCursor fc(footerData.empty() ? NULL : &footerData[0], footerData.size());
  const UInt64 numControlBlocks = fc.ReadNumber();
  if (fc.Error || numControlBlocks > 100000)
    return S_FALSE;

  CObjectVector<CBlock> control;
  for (UInt64 i = 0; i < numControlBlocks; i++)
  {
    CBlock b;
    b.Type = (UInt32)fc.ReadNumber();
    if (!fc.ReadString(b.Method))
      return S_FALSE;
    b.Pos = fc.ReadNumber();
    b.OrigSize = fc.ReadNumber();
    b.CompSize = fc.ReadNumber();
    b.Crc = fc.ReadUInt32();
    if (fc.Error || b.Pos > footer.Pos)
      return S_FALSE;
    b.Pos = footer.Pos - b.Pos;
    control.Add(b);
  }

  // locked flag + comment
  fc.ReadByte();
  const UInt64 commentLen = fc.ReadNumber();
  if (fc.Error || commentLen > 100000)
    return S_FALSE;
  // Older archives store the comment as UCS4 code points; newer ones as
  // UTF-8 bytes.  Skip the UCS4 form and keep the UTF-8 form when present.
  for (UInt64 i = 0; i < commentLen; i++)
    fc.ReadUInt32();
  if (fc.Error)
    return S_FALSE;

  AString commentA;
  if (!fc.Eof())
  {
    AString rr;
    if (!fc.ReadString(rr))
      return S_FALSE;
    if (!fc.Eof())
    {
      const UInt64 len = fc.ReadNumber();
      if (fc.Error || len > fc.Remaining())
        return S_FALSE;
      if (len != 0)
      {
        commentA.SetFrom((const char *)fc._p, (unsigned)len);
        fc._p += (size_t)len;
      }
    }
  }
  if (!commentA.IsEmpty())
    _comment = ConvertArcPath(commentA);

  if (control.IsEmpty() || control[0].Type != kBlock_Header)
    return S_FALSE;
  _controlBlocks = control;
  _sfxSize = control[0].Pos;
  if (_sfxSize > fileSize)
    return S_FALSE;

  {
    std::vector<Byte> headerData;
    if (DecodeBlock(control[0], headerData) != S_OK)
      return S_FALSE;
    if (headerData.size() < 4 || GetUi32(&headerData[0]) != kSignature)
      return S_FALSE;
  }

  _headersSize = 0;
  for (unsigned i = 0; i < control.Size(); i++)
  {
    const CBlock &b = control[i];
    if (b.Type == kBlock_Header || b.Type == kBlock_Dir || b.Type == kBlock_Footer)
      _headersSize += b.CompSize;
  }

  for (unsigned i = 0; i < control.Size(); i++)
  {
    const CBlock &b = control[i];
    if (b.Type != kBlock_Dir)
      continue;
    std::vector<Byte> dirData;
    if (DecodeBlock(b, dirData) != S_OK)
      return S_FALSE;
    if (ParseDirBlock(dirData.empty() ? NULL : &dirData[0], dirData.size(), b.Pos) != S_OK)
      return S_FALSE;
  }

  return S_OK;
}

HRESULT CHandler::ParseDirBlock(const Byte *data, size_t size, UInt64 dirPos)
{
  CCursor c(data, size);

  const UInt64 numBlocks = c.ReadNumber();
  if (c.Error || numBlocks > 1000000)
    return S_FALSE;

  std::vector<UInt64> numFiles((size_t)numBlocks);
  for (UInt64 i = 0; i < numBlocks; i++)
    numFiles[(size_t)i] = c.ReadNumber();

  std::vector<AString> methods((size_t)numBlocks);
  for (UInt64 i = 0; i < numBlocks; i++)
    if (!c.ReadString(methods[(size_t)i]))
      return S_FALSE;

  std::vector<UInt64> offsets((size_t)numBlocks);
  for (UInt64 i = 0; i < numBlocks; i++)
    offsets[(size_t)i] = c.ReadNumber();

  std::vector<UInt64> compSizes((size_t)numBlocks);
  for (UInt64 i = 0; i < numBlocks; i++)
    compSizes[(size_t)i] = c.ReadNumber();

  if (c.Error)
    return S_FALSE;

  UInt64 totalFiles = 0;
  for (UInt64 i = 0; i < numBlocks; i++)
  {
    totalFiles += numFiles[(size_t)i];
    if (totalFiles > 100000000)
      return S_FALSE;
  }

  const UInt64 numDirs = c.ReadNumber();
  if (c.Error || numDirs > 1000000)
    return S_FALSE;

  std::vector<AString> dirs((size_t)numDirs);
  for (UInt64 i = 0; i < numDirs; i++)
    if (!c.ReadString(dirs[(size_t)i]))
      return S_FALSE;

  std::vector<AString> names((size_t)totalFiles);
  for (UInt64 i = 0; i < totalFiles; i++)
    if (!c.ReadString(names[(size_t)i]))
      return S_FALSE;

  std::vector<UInt64> dirNumbers((size_t)totalFiles);
  for (UInt64 i = 0; i < totalFiles; i++)
    dirNumbers[(size_t)i] = c.ReadNumber();

  std::vector<UInt64> sizes((size_t)totalFiles);
  for (UInt64 i = 0; i < totalFiles; i++)
    sizes[(size_t)i] = c.ReadNumber();

  if (c.Error)
    return S_FALSE;

  std::vector<UInt32> times((size_t)totalFiles);
  for (UInt64 i = 0; i < totalFiles; i++)
    times[(size_t)i] = c.ReadUInt32();

  std::vector<Byte> isDirs((size_t)totalFiles);
  for (UInt64 i = 0; i < totalFiles; i++)
    isDirs[(size_t)i] = c.ReadByte();

  std::vector<UInt32> crcs((size_t)totalFiles);
  for (UInt64 i = 0; i < totalFiles; i++)
    crcs[(size_t)i] = c.ReadUInt32();

  if (c.Error)
    return S_FALSE;

  std::vector<UInt32> modes((size_t)totalFiles);
  std::vector<Byte> modeDefined((size_t)totalFiles);
  std::vector<AString> symlinks((size_t)totalFiles);

  for (UInt64 i = 0; i < totalFiles; i++)
  {
    modes[(size_t)i] = isDirs[(size_t)i] ? 0755u : 0644u;
    modeDefined[(size_t)i] = 0;
  }

  while (!c.Eof())
  {
    const UInt64 tag = c.ReadNumber();
    if (c.Error || tag == 0)
      break;
    if (tag == 1)
    {
      const UInt64 count = c.ReadNumber();
      if (c.Error || count > totalFiles)
        return S_FALSE;
      for (UInt64 i = 0; i < count; i++)
      {
        const UInt32 m = c.ReadUInt32();
        modes[(size_t)i] = m;
        modeDefined[(size_t)i] = 1;
      }
    }
    else if (tag == 2)
    {
      const UInt64 count = c.ReadNumber();
      if (c.Error || count > totalFiles)
        return S_FALSE;
      for (UInt64 i = 0; i < count; i++)
      {
        AString target;
        if (!c.ReadString(target))
          return S_FALSE;
        symlinks[(size_t)i] = target;
      }
    }
    else
      break;
  }

  const int blockBase = (int)_blocks.Size();
  for (UInt64 bi = 0; bi < numBlocks; bi++)
  {
    if (offsets[(size_t)bi] > dirPos)
      return S_FALSE;
    CDataBlock db;
    db.Method = methods[(size_t)bi];
    db.Pos = dirPos - offsets[(size_t)bi];
    db.CompSize = compSizes[(size_t)bi];
    db.OrigSize = 0;
    if (IsEncryptedMethod(db.Method))
      _encryptedData = true;
    _blocks.Add(db);
  }

  UInt64 fileIndex = 0;
  for (UInt64 bi = 0; bi < numBlocks; bi++)
  {
    UInt64 sum = 0;
    const UInt64 count = numFiles[(size_t)bi];
    for (UInt64 k = 0; k < count && fileIndex < totalFiles; k++, fileIndex++)
      sum += sizes[(size_t)fileIndex];
    _blocks[blockBase + (int)bi].OrigSize = sum;
  }

  fileIndex = 0;
  for (UInt64 bi = 0; bi < numBlocks; bi++)
  {
    UInt64 offset = 0;
    const UInt64 count = numFiles[(size_t)bi];
    for (UInt64 k = 0; k < count && fileIndex < totalFiles; k++, fileIndex++)
    {
      const size_t fi = (size_t)fileIndex;
      CItem item;
      AString full;
      if (dirNumbers[fi] < numDirs && !dirs[(size_t)dirNumbers[fi]].IsEmpty())
      {
        full = dirs[(size_t)dirNumbers[fi]];
        full += '/';
      }
      full += names[fi];
      item.Path = ConvertArcPath(full);
      item.Size = sizes[fi];
      item.Time = times[fi];
      item.Crc = crcs[fi];
      item.IsDir = (isDirs[fi] != 0);
      item.Mode = modes[fi];
      item.ModeDefined = (modeDefined[fi] != 0);
      if (!symlinks[fi].IsEmpty())
        item.SymLink = ConvertArcPath(symlinks[fi]);
      item.BlockIndex = blockBase + (int)bi;
      item.Offset = offset;
      if (!item.IsDir)
        offset += item.Size;
      _items.Add(item);
    }
  }

  return S_OK;
}

//////////////////////////////////////////////////////////////////////////
// IInArchive

Z7_COM7F_IMF(CHandler::Open(IInStream *stream,
    const UInt64 * /* maxCheckStartPosition */,
    IArchiveOpenCallback *openArchiveCallback))
{
  COM_TRY_BEGIN
  Close();
  UInt64 fileSize = 0;
  if (Open2(stream, fileSize, openArchiveCallback) != S_OK)
  {
    Close();
    return S_FALSE;
  }
  return S_OK;
  COM_TRY_END
}

Z7_COM7F_IMF(CHandler::Close())
{
  _items.Clear();
  _blocks.Clear();
  _controlBlocks.Clear();
  _stream.Release();
  _fileSize = 0;
  _sfxSize = 0;
  _headersSize = 0;
  _comment.Empty();
  _errorMessage.Empty();
  _missingMethods.Empty();
  _cacheBlock = -1;
  _cacheBuf.clear();
  _encryptedHeaders = false;
  _hasEncryptedHeaders = false;
  _encryptedData = false;
  _encryptedMethod.Empty();
  _password.Empty();
  return S_OK;
}

Z7_COM7F_IMF(CHandler::GetNumberOfItems(UInt32 *numItems))
{
  *numItems = _items.Size();
  return S_OK;
}

static const Byte kProps[] =
{
  kpidPath,
  kpidIsDir,
  kpidSize,
  kpidPackSize,
  kpidMTime,
  kpidCRC,
  kpidAttrib,
  kpidPosixAttrib,
  kpidSymLink,
  kpidMethod
};

static const Byte kArcProps[] =
{
  kpidPhySize,
  kpidHeadersSize,
  kpidOffset,
  kpidComment,
  kpidMethod,
  kpidError,
  kpidWarning
};

IMP_IInArchive_Props
IMP_IInArchive_ArcProps

Z7_COM7F_IMF(CHandler::GetArchiveProperty(PROPID propID, PROPVARIANT *value))
{
  COM_TRY_BEGIN
  NCOM::CPropVariant prop;
  switch (propID)
  {
    case kpidPhySize: prop = _fileSize; break;
    case kpidHeadersSize: prop = _headersSize; break;
    case kpidOffset: if (_sfxSize != 0) prop = _sfxSize; break;
    case kpidComment: if (!_comment.IsEmpty()) prop = _comment; break;
    case kpidMethod: if (!_missingMethods.IsEmpty()) prop = AStringToUnicode(_missingMethods); break;
    case kpidEncrypted: if (_hasEncryptedHeaders || _encryptedData) prop = true; break;
    case kpidErrorFlags:
    {
      UInt32 flags = 0;
      if (_encryptedHeaders)
        flags |= kpv_ErrorFlags_EncryptedHeadersError;
      if (!_errorMessage.IsEmpty())
        flags |= kpv_ErrorFlags_HeadersError;
      if (flags != 0)
        prop = flags;
      break;
    }
    case kpidError: if (!_errorMessage.IsEmpty()) prop = AStringToUnicode(_errorMessage); break;
    case kpidWarning:
      if (!_missingMethods.IsEmpty())
      {
        UString s ("Some blocks use unsupported compression methods: ");
        s += AStringToUnicode(_missingMethods);
        prop = s;
      }
      break;
  }
  prop.Detach(value);
  return S_OK;
  COM_TRY_END
}

Z7_COM7F_IMF(CHandler::GetProperty(UInt32 index, PROPID propID, PROPVARIANT *value))
{
  COM_TRY_BEGIN
  NCOM::CPropVariant prop;
  const CItem &item = _items[index];
  switch (propID)
  {
    case kpidPath: prop = item.Path; break;
    case kpidIsDir: prop = item.IsDir; break;
    case kpidSize: prop = item.Size; break;
    case kpidPackSize: prop = (UInt64)0; break;
    case kpidMTime: if (item.Time != 0) PropVariant_SetFrom_UnixTime(prop, item.Time); break;
    case kpidCRC: prop = item.Crc; break;
    case kpidAttrib:
    {
      UInt32 attrib = item.IsDir ? FILE_ATTRIBUTE_DIRECTORY : 0;
      if (item.ModeDefined && (item.Mode & 0200) == 0)
        attrib |= FILE_ATTRIBUTE_READONLY;
      prop = attrib;
      break;
    }
    case kpidPosixAttrib:
      prop = (UInt32)(item.ModeDefined ? item.Mode :
          (item.IsDir ? 0040755u : 0100644u));
      break;
    case kpidSymLink: if (!item.SymLink.IsEmpty()) prop = item.SymLink; break;
    case kpidMethod:
      if (item.BlockIndex >= 0 && item.BlockIndex < (int)_blocks.Size())
        prop = AStringToUnicode(_blocks[(unsigned)item.BlockIndex].Method);
      break;
  }
  prop.Detach(value);
  return S_OK;
  COM_TRY_END
}

// Streaming data-block reader: the block is decoded in a worker thread and
// delivered through a small ring buffer, so extracting a huge solid block no
// longer allocates the whole uncompressed block in memory.

static int ArcBlockReadCb(void *ctx, void *buf, int size);
static int ArcBlockWriteCb(void *ctx, const void *buf, int size);

class CArcBlockStream Z7_final:
  public ISequentialInStream,
  public CMyUnknownImp
{
  public:
  Z7_COM_UNKNOWN_IMP_0
  Z7_IFACE_COM7_IMP(ISequentialInStream)

  CMyComPtr<IInStream> _stream;
  UInt64 _packPos;
  UInt64 _packSize;
  UInt64 _packRead;
  AString _method;

  // Read-ahead cache: the decoder asks for many small chunks, so the archive
  // stream is read in large blocks instead of one ReadFile per request.
  std::vector<Byte> _readBuf;
  size_t _readPos;
  size_t _readAvail;

  NWindows::CThread _thread;
  NWindows::NSynchronization::CCriticalSection _cs;
  NWindows::NSynchronization::CAutoResetEvent _dataEvt;
  NWindows::NSynchronization::CAutoResetEvent _spaceEvt;

  std::vector<Byte> _buf;
  size_t _head;
  size_t _size;
  bool _finished;
  bool _stop;
  int _rc;

  static THREAD_FUNC_DECL ThreadFunc(LPVOID p);
  void Decode();

public:
  CArcBlockStream(): _packPos(0), _packSize(0), _packRead(0),
      _readPos(0), _readAvail(0),
      _head(0), _size(0), _finished(false), _stop(false), _rc(0)
  {
    _buf.resize((size_t)16 << 20); // 16 MB ring buffer
    _readBuf.resize((size_t)4 << 20); // 4 MB read-ahead buffer
    _dataEvt.Create();
    _spaceEvt.Create();
  }
  ~CArcBlockStream();

  HRESULT Init(IInStream *stream, UInt64 packPos, UInt64 packSize, const AString &method);
  HRESULT Skip(UInt64 size);
  HRESULT ReadData(void *data, UInt32 size, UInt32 *processedSize) { return Read(data, size, processedSize); }

  int ReadCb(void *buf, int size);
  int WriteCb(const void *buf, int size);
};

static int ArcBlockReadCb(void *ctx, void *buf, int size)
{
  return ((CArcBlockStream *)ctx)->ReadCb(buf, size);
}

static int ArcBlockWriteCb(void *ctx, const void *buf, int size)
{
  return ((CArcBlockStream *)ctx)->WriteCb(buf, size);
}

THREAD_FUNC_DECL CArcBlockStream::ThreadFunc(LPVOID p)
{
  ((CArcBlockStream *)p)->Decode();
  return THREAD_FUNC_RET_ZERO;
}

void CArcBlockStream::Decode()
{
  _packRead = 0;
  if (_stream)
    _stream->Seek(_packPos, STREAM_SEEK_SET, NULL);
  const int rc = FreeArc_DecompressStream(_method, ArcBlockReadCb, this, ArcBlockWriteCb, this);

  _cs.Enter();
  _rc = rc;
  _finished = true;
  _cs.Leave();
  _dataEvt.Set();
}

HRESULT CArcBlockStream::Init(IInStream *stream, UInt64 packPos, UInt64 packSize, const AString &method)
{
  _stream = stream;
  _packPos = packPos;
  _packSize = packSize;
  _method = method;
  const WRes wres = _thread.Create(ThreadFunc, this);
  return (wres == 0) ? S_OK : E_FAIL;
}

CArcBlockStream::~CArcBlockStream()
{
  _cs.Enter();
  _stop = true;
  _cs.Leave();
  _dataEvt.Set();
  _spaceEvt.Set();
  _thread.Wait_Close();
}

int CArcBlockStream::ReadCb(void *buf, int size)
{
  if (!_stream || size <= 0)
    return 0;
  const UInt64 left = _packSize - _packRead;
  if (left == 0)
    return 0;
  if ((UInt64)size > left)
    size = (int)left;
  // Large requests (grzip reads a whole block at once) must not be cut at the
  // 4 MB read-ahead buffer: hand them directly to the archive stream.
  if ((UInt64)size >= _readBuf.size())
  {
    UInt32 total = 0;
    while (total < (UInt32)size)
    {
      UInt32 got = 0;
      const HRESULT hres = _stream->Read((Byte *)buf + total, (UInt32)size - total, &got);
      if (hres != S_OK || got == 0)
        break;
      total += got;
    }
    if (total == 0)
      return -1;
    _packRead += total;
    return (int)total;
  }
  UInt32 got = 0;
  const HRESULT hres = _stream->Read(buf, (UInt32)size, &got);
  if (hres != S_OK || got == 0)
    return -1;
  _packRead += got;
  return (int)got;
}
int CArcBlockStream::WriteCb(const void *buf, int size)
{
  const Byte *p = (const Byte *)buf;
  int left = size;
  while (left > 0)
  {
    _cs.Enter();
    if (_stop)
    {
      _cs.Leave();
      return -1;
    }
    if (_size < _buf.size())
    {
      const size_t tail = (_head + _size) % _buf.size();
      size_t n = _buf.size() - _size;
      if (n > (size_t)left)
        n = (size_t)left;
      size_t first = _buf.size() - tail;
      if (first > n)
        first = n;
      memcpy(&_buf[tail], p, first);
      if (n > first)
        memcpy(&_buf[0], p + first, n - first);
      _size += n;
      _cs.Leave();
      _dataEvt.Set();
      p += n;
      left -= (int)n;
      continue;
    }
    _cs.Leave();
    _spaceEvt.Lock();
  }
  return size;
}

Z7_COM7F_IMF(CArcBlockStream::Read(void *data, UInt32 size, UInt32 *processedSize))
{
  if (processedSize)
    *processedSize = 0;
  Byte *p = (Byte *)data;
  UInt32 left = size;
  while (left > 0)
  {
    _cs.Enter();
    if (_stop)
    {
      _cs.Leave();
      return S_FALSE;
    }
    if (_size == 0)
    {
      if (_finished)
      {
        _cs.Leave();
        if (_rc < 0)
          return S_FALSE;
        break;
      }
      _cs.Leave();
      _dataEvt.Lock();
      continue;
    }
    size_t n = _size;
    if (n > (size_t)left)
      n = (size_t)left;
    const size_t first = _buf.size() - _head;
    const size_t take = (first < n) ? first : n;
    memcpy(p, &_buf[_head], take);
    if (n > take)
      memcpy(p + take, &_buf[0], n - take);
    _head = (_head + n) % _buf.size();
    _size -= n;
    _cs.Leave();
    _spaceEvt.Set();
    p += n;
    left -= (UInt32)n;
  }
  if (processedSize)
    *processedSize = size - left;
  return S_OK;
}

HRESULT CArcBlockStream::Skip(UInt64 size)
{
  Byte buf[1 << 16];
  while (size > 0)
  {
    UInt32 want = (UInt32)(size < sizeof(buf) ? size : sizeof(buf));
    UInt32 got = 0;
    const HRESULT hres = Read(buf, want, &got);
    if (hres != S_OK || got == 0)
      return S_FALSE;
    size -= got;
  }
  return S_OK;
}
Z7_COM7F_IMF(CHandler::Extract(const UInt32 *indices, UInt32 numItems,
    Int32 testMode, IArchiveExtractCallback *extractCallback))
{
  COM_TRY_BEGIN
  const bool allFilesMode = (numItems == (UInt32)(Int32)-1);
  if (allFilesMode)
    numItems = _items.Size();
  if (numItems == 0)
    return S_OK;

  UInt64 totalSize = 0;
  for (UInt32 i = 0; i < numItems; i++)
    totalSize += _items[allFilesMode ? (unsigned)i : (unsigned)indices[i]].Size;
  RINOK(extractCallback->SetTotal(totalSize))

  if ((_encryptedData || _encryptedHeaders) && _password.IsEmpty())
    GetPasswordFromCallback(extractCallback, _password);

  CMyComPtr2_Create<ICompressProgressInfo, CLocalProgress> lps;
  lps->Init(extractCallback, false);

  UInt64 currentTotalSize = 0;

  CMyComPtr<ISequentialInStream> blockStream;
  CArcBlockStream *blockStreamImpl = NULL;
  std::vector<Byte> ioBuf((size_t)1 << 20);
  int curBlock = -1;
  UInt64 curPos = 0;

  for (UInt32 i = 0; i < numItems; i++)
  {
    if ((i & 31) == 0)
    {
      CLocalProgress *lps2 = lps.ClsPtr();
      lps2->InSize = currentTotalSize;
      lps2->OutSize = currentTotalSize;
      RINOK(lps2->SetCur())
    }

    const UInt32 index = allFilesMode ? i : indices[i];
    const CItem &item = _items[index];

    CMyComPtr<ISequentialOutStream> realOutStream;
    const Int32 askMode = testMode ?
        NExtract::NAskMode::kTest :
        NExtract::NAskMode::kExtract;
    RINOK(extractCallback->GetStream(index, &realOutStream, askMode))

    currentTotalSize += item.Size;

    if (!testMode && !realOutStream)
      continue;
    RINOK(extractCallback->PrepareOperation(askMode))

    Int32 opRes = NExtract::NOperationResult::kOK;
    if (!item.IsDir && item.Size != 0)
    {
      const CDataBlock &db = _blocks[(unsigned)item.BlockIndex];
      if (IsEncryptedMethod(db.Method))
      {
        const Byte *data = NULL;
        size_t bsize = 0;
        const HRESULT res = GetBlockData(item.BlockIndex, &data, &bsize);
        if (res != S_OK)
          opRes = (res == E_NOTIMPL) ?
              NExtract::NOperationResult::kUnsupportedMethod :
              NExtract::NOperationResult::kDataError;
        else if (item.Offset > bsize || item.Size > bsize - item.Offset || item.Size > 0xFFFFFFFF)
          opRes = NExtract::NOperationResult::kDataError;
        else
        {
          const Byte *p = data + item.Offset;
          if (!testMode && realOutStream)
            RINOK(WriteStream(realOutStream, p, (size_t)item.Size))
          if (CrcCalc(p, (UInt32)item.Size) != item.Crc)
            opRes = NExtract::NOperationResult::kCRCError;
        }
      }
      else
      {
        if (!blockStream || item.BlockIndex != curBlock || item.Offset < curPos)
        {
          blockStreamImpl = new CArcBlockStream;
          blockStream = (ISequentialInStream *)blockStreamImpl;
          RINOK(blockStreamImpl->Init(_stream, db.Pos, db.CompSize, db.Method))
          curBlock = item.BlockIndex;
          curPos = 0;
        }
        if (item.Offset > curPos)
        {
          if (blockStreamImpl->Skip(item.Offset - curPos) != S_OK)
            opRes = NExtract::NOperationResult::kDataError;
          else
            curPos = item.Offset;
        }
        if (opRes == NExtract::NOperationResult::kOK)
        {
          UInt32 crc = CRC_INIT_VAL;
          UInt64 left = item.Size;
          while (left > 0)
          {
            Byte *buf = &ioBuf[0];
            UInt32 want = (UInt32)(left < (UInt64)ioBuf.size() ? left : (UInt64)ioBuf.size());
            UInt32 got = 0;
            const HRESULT hres = blockStreamImpl->ReadData(buf, want, &got);
            if (hres != S_OK || got == 0)
            {
              opRes = NExtract::NOperationResult::kDataError;
              break;
            }
            crc = CrcUpdate(crc, buf, got);
            if (!testMode && realOutStream)
              RINOK(WriteStream(realOutStream, buf, got))
            left -= got;
          }
          if (opRes == NExtract::NOperationResult::kOK && CRC_GET_DIGEST(crc) != item.Crc)
            opRes = NExtract::NOperationResult::kCRCError;
          curPos = item.Offset + item.Size;
        }
      }
    }
    RINOK(extractCallback->SetOperationResult(opRes))
  }
  return S_OK;
  COM_TRY_END
}
Z7_COM7F_IMF(CHandler::GetStream(UInt32 index, ISequentialInStream **stream))
{
  COM_TRY_BEGIN
  const CItem &item = _items[index];
  if (item.IsDir || item.Size > 0xFFFFFFFF)
    return S_FALSE;
  const Byte *data = NULL;
  size_t size = 0;
  RINOK(GetBlockData(item.BlockIndex, &data, &size))
  if (item.Offset > size || item.Size > size - item.Offset)
    return S_FALSE;
  Create_BufInStream_WithNewBuffer(data + item.Offset, (size_t)item.Size, stream);
  return S_OK;
  COM_TRY_END
}

//////////////////////////////////////////////////////////////////////////
// writing

static void SplitArcPath(const UString &path, UString &dir, UString &name)
{
  UString p;
  for (unsigned i = 0; i < path.Len(); i++)
  {
    wchar_t c = path[i];
    if (c == L'\\')
      c = L'/';
    p += c;
  }
  int slash = -1;
  for (unsigned i = 0; i < p.Len(); i++)
    if (p[i] == L'/')
      slash = (int)i;
  if (slash < 0)
  {
    dir.Empty();
    name = p;
  }
  else
  {
    dir = p.Left((unsigned)slash);
    name = p.Ptr((unsigned)slash + 1);
  }
  while (!dir.IsEmpty() && dir[0] == L'/')
    dir.DeleteFrontal(1);
}

struct CWFile
{
  UString Path;
  UString Dir;
  UString Name;
  UInt64 Size;
  UInt32 Time;
  UInt32 Mode;
  UInt32 Crc;
  bool IsDir;
  bool IsSymLink;
  UString Link;
  unsigned Index;
  bool NewData;
  UInt32 IndexInArchive;
};

// Sequential stream that concatenates the contents of all files of a solid
// block, computing each file's CRC32 on the fly.
class CSolidInStream Z7_final:
  public ISequentialInStream,
  public CMyUnknownImp
{
  Z7_COM_UNKNOWN_IMP_1(ISequentialInStream)
  Z7_IFACE_COM7_IMP(ISequentialInStream)

  IArchiveUpdateCallback *_callback;
  CHandler *_handler;
  CObjectVector<CWFile> *_files;
  unsigned _index;
  unsigned _endIndex;
  unsigned _start;
  CObjectVector<CMyComPtr<ISequentialInStream>> _streams;
  CMyComPtr<ISequentialInStream> _cur;
  UInt32 _crc;
  UInt64 _fileRead;
  std::vector<Byte> _readBuf;
  size_t _readPos;
  size_t _readAvail;

  HRESULT OpenNextNewFile()
  {
    for (;;)
    {
      if (_index >= _endIndex)
        return S_FALSE;
      CWFile &f = (*_files)[_index];
      if (f.IsDir || f.IsSymLink || f.Size == 0 || !f.NewData)
      {
        if (!f.NewData && !f.IsDir && !f.IsSymLink && f.Size != 0)
          return S_OK; // old file: served directly by Read()
        _index++;
        continue;
      }
      _cur = _streams[_index - _start];
      if (!_cur)
        return E_FAIL;
      _crc = CRC_INIT_VAL;
      _fileRead = 0;
      return S_OK;
    }
  }

public:
  CSolidInStream(IArchiveUpdateCallback *callback, CHandler *handler,
      CObjectVector<CWFile> &files, unsigned startIndex, unsigned endIndex):
    _callback(callback), _handler(handler), _files(&files),
    _index(startIndex), _endIndex(endIndex), _crc(0), _fileRead(0),
    _start(startIndex), _readPos(0), _readAvail(0)
  {
    _readBuf.resize((size_t)4 << 20);
  }

  HRESULT Prefetch()
  {
    _streams.Clear();
    for (unsigned i = _start; i < _endIndex; i++)
    {
      CWFile &f = (*_files)[i];
      if (f.IsDir || f.IsSymLink || f.Size == 0 || !f.NewData)
      {
        _streams.Add(NULL);
        continue;
      }
      CMyComPtr<ISequentialInStream> s;
      RINOK(_callback->GetStream(f.Index, &s))
      if (!s)
        return E_FAIL;
      _streams.Add(s);
    }
    return S_OK;
  }

  UInt32 GetCrc() const { return _crc; }

};

Z7_COM7F_IMF(CSolidInStream::Read(void *data, UInt32 size, UInt32 *processedSize))
{
  if (processedSize)
    *processedSize = 0;

  for (;;)
  {
    if (_index < _endIndex && !(*_files)[_index].NewData)
    {
      CWFile &of = (*_files)[_index];
      if (of.IsDir || of.IsSymLink || of.Size == 0)
      {
        _index++;
        continue;
      }
      const UInt64 left = of.Size - _fileRead;
      if (left == 0)
      {
        _index++;
        _fileRead = 0;
        continue;
      }
      UInt32 want = (UInt32)(left < size ? left : size);
      RINOK(_handler->ReadOldItemData(of.IndexInArchive, _fileRead, data, want))
      _fileRead += want;
      if (_fileRead == of.Size)
      {
        _index++;
        _fileRead = 0;
      }
      if (processedSize)
        *processedSize = want;
      return S_OK;
    }
    if (!_cur)
    {
      const HRESULT res = OpenNextNewFile();
      if (res == S_FALSE)
        return S_OK;
      RINOK(res)
      _readAvail = 0;
    }
    if (_readAvail == 0)
    {
      CWFile &f2 = (*_files)[_index];
      const UInt64 left = f2.Size - _fileRead;
      UInt32 want = (UInt32)(left < (UInt64)_readBuf.size() ? left : (UInt64)_readBuf.size());
      UInt32 got = 0;
      RINOK(_cur->Read(&_readBuf[0], want, &got))
      if (got == 0)
        return S_FALSE;
      _readPos = 0;
      _readAvail = got;
    }
    size_t n = _readAvail;
    if (n > (size_t)size)
      n = (size_t)size;
    memcpy(data, &_readBuf[_readPos], n);
    _readPos += n;
    _readAvail -= n;
    {
      CWFile &f2 = (*_files)[_index];
      _crc = CrcUpdate(_crc, data, (UInt32)n);
      _fileRead += n;
      if (_fileRead == f2.Size)
      {
        f2.Crc = CRC_GET_DIGEST(_crc);
        _index++;
        _cur.Release();
        _fileRead = 0;
        _readAvail = 0;
      }
    }
    if (processedSize)
      *processedSize = (UInt32)n;
    return S_OK;
    // end of the current file
    CWFile &f = (*_files)[_index];
    if (_fileRead != f.Size)
      return S_FALSE;
    f.Crc = CRC_GET_DIGEST(_crc);
    _index++;
    _cur.Release();
    _fileRead = 0;
    if (size == 0)
      return S_OK;
  }
}

struct CFileReadCtx
{
  FILE *File;
};

static int FA_FileRead(void *ctx, void *buf, int size)
{
  return (int)fread(buf, 1, (size_t)size, ((CFileReadCtx *)ctx)->File);
}

static int FA_StreamRead(void *ctx, void *buf, int size)
{
  UInt32 got = 0;
  const HRESULT hres = ((ISequentialInStream *)ctx)->Read(buf, (UInt32)size, &got);
  if (hres != S_OK)
    return -1;
  return (int)got;
}

static int FA_StreamWrite(void *ctx, const void *buf, int size)
{
  ISequentialOutStream *stream = (ISequentialOutStream *)ctx;
  UInt32 processed = 0;
  const HRESULT hres = stream->Write(buf, (UInt32)size, &processed);
  if (hres != S_OK)
    return -1;
  return (int)processed;
}

// Builds the (compression method with :k key, stored method without key) pair.
// The archive stores the hidden variant; the actual compression uses the key.
static HRESULT MakeMethodPair(const AString &base, const char *password,
    const AString &alg, AString &compressMethod, AString &storeMethod)
{
  compressMethod = base;
  storeMethod = base;
  if (!password || !*password)
    return S_OK;

  char enc[kMaxMethodStrLen];
  char hidden[kMaxMethodStrLen];
  const int rc = FreeArc_GenerateEncryptionMethod(alg, password, enc, sizeof(enc));
  if (rc < 0)
    return S_FALSE;
  FreeArc_HideEncryptionKeys(enc, hidden, sizeof(hidden));

  compressMethod = base;
  compressMethod += "+";
  compressMethod += enc;
  storeMethod = base;
  storeMethod += "+";
  storeMethod += hidden;
  return S_OK;
}

static HRESULT WriteDataBlock(ISequentialOutStream *outStream, UInt64 &outPos,
    const AString &baseMethod, const char *password, const AString &alg,
    CSolidInStream *inStream, UInt64 origSize, CDataBlock &res)
{
  AString compressMethod, storeMethod;
  RINOK(MakeMethodPair(baseMethod, password, alg, compressMethod, storeMethod))
  res.Method = storeMethod;
  res.OrigSize = origSize;
  res.Pos = outPos;
  res.CompSize = 0;
  if (origSize == 0)
    return S_OK;

  CMyComPtr<ISequentialInStream> in = inStream;
  CCountingOutStream *counter = new CCountingOutStream;
  CMyComPtr<ISequentialOutStream> counted = counter;
  counter->Stream = outStream;

  if (IsStoringMethod(compressMethod))
  {
    for (;;)
    {
      Byte buf[1 << 16];
      UInt32 got = 0;
      RINOK(in->Read(buf, sizeof(buf), &got))
      if (got == 0)
        break;
      RINOK(WriteStream(counted, buf, got))
    }
    res.CompSize = counter->Count;
    outPos += counter->Count;
    return S_OK;
  }

  if (!FreeArc_IsMethodSupported(compressMethod))
    return E_NOTIMPL;

  // Direct write: the encoder pulls the data from the 7-Zip stream on its
  // worker thread and pushes the compressed bytes straight into the archive.
  // No temporary file and no intermediate copy.
  const int prc = FreeArc_CompressStream(compressMethod, FA_StreamRead, (void *)(ISequentialInStream *)in,
      FA_StreamWrite, (void *)(ISequentialOutStream *)counted);
  if (prc < 0)
    return S_FALSE;

  res.CompSize = counter->Count;
  outPos += counter->Count;
  return S_OK;
}

static HRESULT WriteControlBlock(ISequentialOutStream *outStream, UInt64 &outPos,
    UInt32 type, const AString &baseMethod, const char *password,
    const AString &alg, bool store,
    const std::vector<Byte> &content, CBlock &res)
{
  AString compressMethod, storeMethod;
  if (store)
  {
    compressMethod = baseMethod;
    storeMethod = baseMethod;
  }
  else
  {
    RINOK(MakeMethodPair(baseMethod, password, alg, compressMethod, storeMethod))
  }
  res.Type = type;
  res.Method = storeMethod;
  res.Pos = outPos;
  res.OrigSize = content.size();
  res.Crc = content.empty() ? 0 : CrcCalc(&content[0], (UInt32)content.size());

  std::vector<Byte> comp;
  if (!store && !content.empty())
  {
    const HRESULT hres = CompressBuffer(compressMethod, &content[0], content.size(), comp);
    if (hres != S_OK)
      return hres;
  }
  else
    comp = content;

  if (!comp.empty())
    RINOK(WriteStream(outStream, &comp[0], comp.size()))
  res.CompSize = comp.size();
  outPos += comp.size();

  CByteWriter w;
  w.WriteUInt32(kSignature);
  w.WriteNumber(type);
  w.WriteString(res.Method);
  w.WriteNumber(res.OrigSize);
  w.WriteNumber(res.CompSize);
  w.WriteUInt32(res.Crc);
  w.WriteUInt32(CrcCalc(&w.Buf[0], (UInt32)w.Buf.size()));
  RINOK(WriteStream(outStream, &w.Buf[0], w.Buf.size()))
  outPos += w.Buf.size();
  return S_OK;
}

Z7_COM7F_IMF(CHandler::SetProperties(const wchar_t * const *names,
    const PROPVARIANT *values, UInt32 numProps))
{
  for (UInt32 i = 0; i < numProps; i++)
  {
    UString name = names[i];
    name.MakeLower_Ascii();
    if (name.IsEmpty())
      return E_INVALIDARG;
    const PROPVARIANT &value = values[i];

    if (name.IsEqualTo("x") || name.IsEqualTo("level"))
    {
      UInt32 level = 5;
      if (value.vt == VT_UI4)
        level = value.ulVal;
      else if (value.vt == VT_UI8)
        level = (UInt32)value.uhVal.QuadPart;
      else if (value.vt == VT_BSTR)
        level = (UInt32)wcstoul(value.bstrVal, NULL, 10);
      else if (value.vt == VT_EMPTY)
        level = 5;
      else
        return E_INVALIDARG;
      _level = level;
      continue;
    }
    if (name.IsEqualTo("m") || name.IsEqualTo("method") || name.IsEqualTo("0"))
    {
      if (value.vt == VT_BSTR)
        _method = UnicodeStringToMultiByte(value.bstrVal, CP_ACP);
      else
        return E_INVALIDARG;
      continue;
    }
    if (name.IsEqualTo("s") || name.IsEqualTo("solid"))
    {
      UInt64 size = kDefaultSolidBlockSize;
      if (value.vt == VT_EMPTY)
        size = kDefaultSolidBlockSize;
      else if (value.vt == VT_BSTR)
      {
        AString a = UnicodeStringToMultiByte(value.bstrVal, CP_ACP);
        a.MakeLower_Ascii();
        if (a.IsEqualTo("on") || a.IsEqualTo("all"))
          size = ~(UInt64)0;
        else if (a.IsEqualTo("off") || a.IsEqualTo("none") || a.IsEqualTo("0"))
          size = 0;
        else
        {
          UInt32 v = 0;
          if (!ParseMemSize(a, 0, v))
            return E_INVALIDARG;
          size = v;
        }
      }
      else
        return E_INVALIDARG;
      _solidBlockSize = size;
      continue;
    }
    if (name.IsEqualTo("he"))
    {
      // GUI "encrypt file names" option (7-Zip sends "he" = on/off).
      bool on = false;
      if (value.vt == VT_BOOL)
        on = (value.boolVal != VARIANT_FALSE);
      else if (value.vt == VT_EMPTY)
        on = true;
      else if (value.vt == VT_BSTR)
      {
        AString v = UnicodeStringToMultiByte(value.bstrVal, CP_ACP);
        v.MakeLower_Ascii();
        on = (v.IsEqualTo("on") || v.IsEqualTo("yes") || v.IsEqualTo("1"));
      }
      else
        return E_INVALIDARG;
      if (on)
        _hpSameAsDataPassword = true;
      else
      {
        _hpSameAsDataPassword = false;
        _hpPassword.Empty();
      }
      continue;
    }
    if (name.IsEqualTo("hp"))
    {
      // -mhp=<password>  : encrypt DIR/FOOTER with this password
      // -mhp=on          : encrypt headers with the -p password
      if (value.vt == VT_EMPTY)
        _hpSameAsDataPassword = true;
      else if (value.vt == VT_BSTR)
      {
        AString v = UnicodeStringToMultiByte(value.bstrVal, CP_ACP);
        if (v.IsEmpty() || v.IsEqualTo("on") || v.IsEqualTo("yes") || v.IsEqualTo("1"))
          _hpSameAsDataPassword = true;
        else
          _hpPassword = v;
      }
      else
        return E_INVALIDARG;
      continue;
    }
    if (name.IsEqualTo("em"))
    {
      // GUI encryption method combo (e.g. "AES-256", "Blowfish").
      if (value.vt == VT_BSTR)
      {
        AString v = UnicodeStringToMultiByte(value.bstrVal, CP_ACP);
        v.MakeLower_Ascii();
        if (v.Find('/') < 0)
          v += "/ctr";
        _encAlgorithm = v;
      }
      else if (value.vt == VT_EMPTY)
        _encAlgorithm.Empty();
      else
        return E_INVALIDARG;
      continue;
    }
    if (name.IsEqualTo("enc") || name.IsEqualTo("encrypt"))
    {
      if (value.vt == VT_BSTR)
        _encAlgorithm = UnicodeStringToMultiByte(value.bstrVal, CP_ACP);
      else
        return E_INVALIDARG;
      continue;
    }
    // Other properties (mt, etc.) are ignored.
  }
  return S_OK;
}

Z7_COM7F_IMF(CHandler::GetFileTimeType(UInt32 *type))
{
  *type = NFileTimeType::kUnix;
  return S_OK;
}

static const char *kDefaultDirMethodCanonical = "lzma:1mb:normal:bt4:32";

static AString MakeDataMethod(UInt32 level, const AString &userMethod)
{
  if (!userMethod.IsEmpty())
    return userMethod;
  if (level == 0)
    return AString(kStoreMethod);

  // Method chains of the same shape that FreeArc (arc.exe -mX) uses:
  //   rep (long-range matches) + exe (x86 BCJ) + delta + lzma
  // The dictionary/memory limits are kept moderate so that the 7-Zip process
  // does not need gigabytes of RAM for a 64 MB solid block.
  if (level <= 2)
    return AString("rep:32m+exe+delta+4x4:lzma:16mb:fast:ht4:32");
  if (level <= 4)
    return AString("rep:64m+exe+delta+4x4:lzma:32mb:normal:bt4:64");
  if (level <= 6)
    return AString("rep:96m+exe+delta+4x4:lzma:64mb:normal:bt4:64");
  if (level <= 8)
    return AString("rep:128m+exe+delta+4x4:lzma:64mb:max:bt4:128");
  return AString("rep:128m+exe+delta+4x4:lzma:64mb:max:bt4:256");
}

Z7_COM7F_IMF(CHandler::UpdateItems(ISequentialOutStream *outStream, UInt32 numItems,
    IArchiveUpdateCallback *callback))
{
  COM_TRY_BEGIN
  if (!callback)
    return E_FAIL;

  // Password for creating an encrypted archive (-p).  7-Zip passes it via the
  // standard ICryptoGetTextPassword callback.
  if (_password.IsEmpty())
    GetPasswordFromCallback(callback, _password);
  if (_hpSameAsDataPassword && _hpPassword.IsEmpty())
    _hpPassword = _password;

  return WriteArchive(outStream, numItems, callback);
  COM_TRY_END
}

HRESULT CHandler::WriteArchive(ISequentialOutStream *outStream, UInt32 numItems,
    IArchiveUpdateCallback *callback)
{
  CObjectVector<CWFile> files;

  for (UInt32 i = 0; i < numItems; i++)
  {
    Int32 newData, newProps;
    UInt32 indexInArchive;
    RINOK(callback->GetUpdateItemInfo(i, &newData, &newProps, &indexInArchive))


    CWFile f;
    f.Index = i;
    f.Crc = 0;
    f.Time = 0;
    f.Mode = 0;
    f.Size = 0;
    f.IsDir = false;
    f.IsSymLink = false;
    f.NewData = IntToBool(newData);
    f.IndexInArchive = indexInArchive;

    if (IntToBool(newProps))
    {
      {
        NCOM::CPropVariant prop;
        RINOK(callback->GetProperty(i, kpidPath, &prop))
        if (prop.vt == VT_BSTR)
          f.Path = prop.bstrVal;
        else if (prop.vt != VT_EMPTY)
          return E_INVALIDARG;
      }
      {
        NCOM::CPropVariant prop;
        RINOK(callback->GetProperty(i, kpidIsDir, &prop))
        f.IsDir = (prop.vt == VT_BOOL) ? (prop.boolVal != VARIANT_FALSE) : false;
      }
      {
        NCOM::CPropVariant prop;
        RINOK(callback->GetProperty(i, kpidMTime, &prop))
        if (prop.vt == VT_FILETIME)
        {
          UInt32 t = 0;
          if (NTime::FileTime_To_UnixTime(prop.filetime, t))
            f.Time = t;
        }
      }
      {
        NCOM::CPropVariant prop;
        RINOK(callback->GetProperty(i, kpidPosixAttrib, &prop))
        if (prop.vt == VT_UI4)
          f.Mode = prop.ulVal;
      }
      {
        NCOM::CPropVariant prop;
        RINOK(callback->GetProperty(i, kpidSymLink, &prop))
        if (prop.vt == VT_BSTR)
        {
          f.Link = prop.bstrVal;
          f.IsSymLink = true;
          f.IsDir = false;
          f.Size = 0;
        }
      }
    }

    if (IntToBool(newData))
    {
      NCOM::CPropVariant prop;
      RINOK(callback->GetProperty(i, kpidSize, &prop))
      if (prop.vt == VT_UI8)
        f.Size = prop.uhVal.QuadPart;
      else if (prop.vt == VT_UI4)
        f.Size = prop.ulVal;
      else if (prop.vt == VT_EMPTY)
        f.Size = 0;
      else
        return E_INVALIDARG;
    }
    else
    {
      // Existing item: copy metadata and data from the old archive.
      if (indexInArchive >= _items.Size())
        return E_INVALIDARG;
      const CItem &oi = _items[indexInArchive];
      if (!IntToBool(newProps))
      {
        f.Path = oi.Path;
        f.Time = oi.Time;
        f.Mode = oi.Mode;
        f.IsDir = oi.IsDir;
        f.Link = oi.SymLink;
        f.IsSymLink = !oi.SymLink.IsEmpty();
      }
      f.Size = oi.Size;
      f.Crc = oi.Crc;
    }

    SplitArcPath(f.Path, f.Dir, f.Name);
    if (f.IsDir)
      f.Size = 0;
    files.Add(f);
  }


  UInt64 outPos = 0;

  // HEADER block
  std::vector<Byte> header;
  {
    CByteWriter w;
    w.WriteUInt32(kSignature);
    w.WriteUInt32(kArchiveVersion);
    header = w.Buf;
  }

  AString storeMethod (kStoreMethod);
  AString dirMethod (kDefaultDirMethodCanonical);
  const AString dataMethod = MakeDataMethod((_level == (UInt32)(Int32)-1) ? 5 : _level, _method);


  CBlock headerBlock;
  RINOK(WriteControlBlock(outStream, outPos, kBlock_Header,
      storeMethod, NULL, _encAlgorithm, true, header, headerBlock))

  // DATA blocks: split the file list into solid groups, then stream each group
  // through the encoder.  A group always contains a contiguous range of items
  // (directories and empty files included) so that the per-block file counts
  // stay in sync with the archive item order.
  CObjectVector<CDataBlock> blocks;
  std::vector<unsigned> blockCounts;

  {
    unsigned blockStart = 0;
    UInt64 blockSize = 0;
    for (unsigned i = 0; i < files.Size(); i++)
    {
      const CWFile &f = files[i];
      if (!f.IsDir && !f.IsSymLink)
        blockSize += f.Size;
      const bool last = (i + 1 == files.Size());
      bool flushNow = last;
      if (_solidBlockSize == 0)
        flushNow = last || (!f.IsDir && !f.IsSymLink);
      else if (_solidBlockSize != ~(UInt64)0 && blockSize >= _solidBlockSize)
        flushNow = true;
      if (flushNow)
      {
        const unsigned blockEnd = i + 1;
        CSolidInStream *solidSpec = new CSolidInStream(callback, this, files, blockStart, blockEnd);
        RINOK(solidSpec->Prefetch())
        CMyComPtr<ISequentialInStream> solid = solidSpec;
        CDataBlock db;
        RINOK(WriteDataBlock(outStream, outPos, dataMethod, _password.Ptr(), _encAlgorithm, solidSpec, blockSize, db))
        blocks.Add(db);
        blockCounts.push_back(blockEnd - blockStart);
        blockStart = blockEnd;
        blockSize = 0;
      }
    }
  }

  const UInt64 dirBlockPos = outPos;

  // DIRECTORY block
  std::vector<Byte> dirData;
  {
    CByteWriter w;
    w.WriteNumber(blocks.Size());
    for (unsigned bi = 0; bi < blocks.Size(); bi++)
      w.WriteNumber(bi < blockCounts.size() ? blockCounts[bi] : 0);
    for (unsigned bi = 0; bi < blocks.Size(); bi++)
      w.WriteString(blocks[bi].Method);
    for (unsigned bi = 0; bi < blocks.Size(); bi++)
      w.WriteNumber(dirBlockPos - blocks[bi].Pos);
    for (unsigned bi = 0; bi < blocks.Size(); bi++)
      w.WriteNumber(blocks[bi].CompSize);

    // directories
    CObjectVector<AString> dirs;
    std::vector<unsigned> dirNumbers(files.Size());
    for (unsigned i = 0; i < files.Size(); i++)
    {
      AString d = UnicodeStringToMultiByte(files[i].Dir, CP_UTF8);
      d.Replace('\\', '/');
      int found = -1;
      for (unsigned k = 0; k < dirs.Size(); k++)
        if (dirs[k] == d)
        {
          found = (int)k;
          break;
        }
      if (found < 0)
      {
        found = (int)dirs.Size();
        dirs.Add(d);
      }
      dirNumbers[i] = (unsigned)found;
    }

    w.WriteNumber(dirs.Size());
    for (unsigned i = 0; i < dirs.Size(); i++)
      w.WriteString(dirs[i]);

    for (unsigned i = 0; i < files.Size(); i++)
    {
      AString n = UnicodeStringToMultiByte(files[i].Name, CP_UTF8);
      n.Replace('\\', '/');
      w.WriteString(n);
    }
    for (unsigned i = 0; i < files.Size(); i++)
      w.WriteNumber(dirNumbers[i]);
    for (unsigned i = 0; i < files.Size(); i++)
      w.WriteNumber(files[i].IsDir ? 0 : files[i].Size);
    for (unsigned i = 0; i < files.Size(); i++)
      w.WriteUInt32(files[i].Time);
    for (unsigned i = 0; i < files.Size(); i++)
      w.WriteByte(files[i].IsDir ? 1 : 0);
    for (unsigned i = 0; i < files.Size(); i++)
      w.WriteUInt32(files[i].Crc);

    bool needModes = false;
    for (unsigned i = 0; i < files.Size(); i++)
    {
      const UInt32 def = files[i].IsDir ? 0755u : 0644u;
      if (files[i].Mode != 0 && (files[i].Mode & 07777) != def)
        needModes = true;
    }
    if (needModes)
    {
      w.WriteNumber(1);
      w.WriteNumber(files.Size());
      for (unsigned i = 0; i < files.Size(); i++)
      {
        UInt32 m = files[i].Mode;
        if (m == 0)
          m = files[i].IsDir ? 0040755u : 0100644u;
        w.WriteUInt32(m);
      }
    }

    bool needLinks = false;
    for (unsigned i = 0; i < files.Size(); i++)
      if (files[i].IsSymLink)
        needLinks = true;
    if (needLinks)
    {
      w.WriteNumber(2);
      w.WriteNumber(files.Size());
      for (unsigned i = 0; i < files.Size(); i++)
      {
        AString target;
        if (files[i].IsSymLink)
        {
          target = UnicodeStringToMultiByte(files[i].Link, CP_ACP);
          target.Replace('\\', '/');
        }
        w.WriteString(target);
      }
    }

    w.WriteNumber(0);
    dirData = w.Buf;
  }


  CBlock dirBlock;
  RINOK(WriteControlBlock(outStream, outPos, kBlock_Dir,
      dirMethod, _hpPassword.Ptr(), _encAlgorithm, false, dirData, dirBlock))

  // FOOTER block
  const UInt64 footerPos = outPos;
  std::vector<Byte> footerData;
  {
    CByteWriter w;
    w.WriteNumber(2);
    w.WriteNumber(kBlock_Header);
    w.WriteString(headerBlock.Method);
    w.WriteNumber(footerPos - headerBlock.Pos);
    w.WriteNumber(headerBlock.OrigSize);
    w.WriteNumber(headerBlock.CompSize);
    w.WriteUInt32(headerBlock.Crc);

    w.WriteNumber(kBlock_Dir);
    w.WriteString(dirBlock.Method);
    w.WriteNumber(footerPos - dirBlock.Pos);
    w.WriteNumber(dirBlock.OrigSize);
    w.WriteNumber(dirBlock.CompSize);
    w.WriteUInt32(dirBlock.Crc);

    w.WriteByte(0);      // not locked
    w.WriteNumber(0);    // UCS4 comment length
    w.WriteString("");   // recovery record settings
    w.WriteNumber(0);    // UTF-8 comment length
    footerData = w.Buf;
  }


  CBlock footerBlock;
  RINOK(WriteControlBlock(outStream, outPos, kBlock_Footer,
      dirMethod, _hpPassword.Ptr(), _encAlgorithm, false, footerData, footerBlock))

  // Every item is reported once, so that 7-Zip's progress accounting is right.
  for (unsigned i = 0; i < files.Size(); i++)
    RINOK(callback->SetOperationResult(NUpdate::NOperationResult::kOK))

  return S_OK;
}

IMP_CreateArcIn
IMP_CreateArcOut

REGISTER_ARC_R(
  "Arc", "arc", NULL, 0x2E,
  0, NULL, 0,
  NArcInfoFlags::kStartOpen,
  0,
  CreateArc, CreateArcOut, NULL)

}}
