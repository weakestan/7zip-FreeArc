// arcinfo.cpp - FreeArc .arc structure dumper (development tool)
// Builds against 7-Zip's LZMA decoder (C/LzmaDec.c, C/7zCrc.c).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <string>

extern "C" {
#include "LzmaDec.h"
#include "7zCrc.h"
}

static void *SzAlloc(ISzAllocPtr p, size_t size) { (void)p; return malloc(size); }
static void SzFree(ISzAllocPtr p, void *address) { (void)p; free(address); }
static ISzAlloc g_Alloc = { SzAlloc, SzFree };

static const unsigned SIG = 0x01437241;

struct Cursor {
  const unsigned char *p;
  const unsigned char *end;
  bool bad;
  Cursor(const unsigned char *b, size_t n) : p(b), end(b + n), bad(false) {}

  unsigned long long ReadNumber() {
    if (p >= end) { bad = true; return 0; }
    const unsigned char b0 = *p;
    if ((b0 & 1) == 0) { p += 1; return (b0 & 0xFFu) >> 1; }
    if (p + 2 > end) { bad = true; return 0; }
    if ((b0 & 3) == 1) { unsigned v = b0 | (p[1] << 8); p += 2; return (v & 0xFFFFu) >> 2; }
    if (p + 4 > end) { bad = true; return 0; }
    if ((b0 & 7) == 3) { unsigned v = b0 | (p[1] << 8) | (p[2] << 16); p += 3; return (v & 0xFFFFFFu) >> 3; }
    if ((b0 & 15) == 7) { unsigned v = b0 | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24); p += 4; return v >> 4; }
    if (p + 8 > end) { bad = true; return 0; }
    unsigned long long v = 0;
    for (int i = 0; i < 8; i++) v |= ((unsigned long long)p[i]) << (8 * i);
    if ((b0 & 31) == 15) { p += 5; return (v & (((unsigned long long)1 << 40) - 1)) >> 5; }
    if ((b0 & 63) == 31) { p += 6; return (v & (((unsigned long long)1 << 48) - 1)) >> 6; }
    if ((b0 & 127) == 63) { p += 7; return (v & (((unsigned long long)1 << 56) - 1)) >> 7; }
    if (b0 == 127) { p += 8; return v >> 8; }
    p += 1;
    if (p + 8 > end) { bad = true; return 0; }
    v = 0;
    for (int i = 0; i < 8; i++) v |= ((unsigned long long)p[i]) << (8 * i);
    p += 8;
    return v;
  }
  unsigned ReadU32() {
    if (p + 4 > end) { bad = true; return 0; }
    unsigned v = p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24);
    p += 4;
    return v;
  }
  unsigned ReadU8() { if (p >= end) { bad = true; return 0; } return *p++; }
  std::string ReadString() {
    const unsigned char *e = (const unsigned char *)memchr(p, 0, end - p);
    if (!e) { bad = true; return std::string(); }
    std::string s((const char *)p, e - p);
    p = e + 1;
    return s;
  }
  bool Eof() const { return p >= end; }
};

struct Method {
  std::string name;
  std::vector<std::string> params;
};

static std::vector<Method> ParseChain(const std::string &s) {
  std::vector<Method> res;
  size_t start = 0;
  while (start <= s.size()) {
    size_t plus = s.find('+', start);
    std::string stage = (plus == std::string::npos) ? s.substr(start) : s.substr(start, plus - start);
    if (!stage.empty()) {
      Method m;
      size_t c = stage.find(':');
      m.name = (c == std::string::npos) ? stage : stage.substr(0, c);
      size_t pos = (c == std::string::npos) ? stage.size() : c + 1;
      while (pos <= stage.size()) {
        size_t n = stage.find(':', pos);
        std::string param = (n == std::string::npos) ? stage.substr(pos) : stage.substr(pos, n - pos);
        if (!param.empty()) m.params.push_back(param);
        if (n == std::string::npos) break;
        pos = n + 1;
      }
      for (char &ch : m.name) ch = (char)tolower((unsigned char)ch);
      res.push_back(m);
    }
    if (plus == std::string::npos) break;
    start = plus + 1;
  }
  return res;
}

static bool ParseMem(const std::string &s, unsigned long long &v) {
  if (s.empty()) return false;
  char *end = NULL;
  unsigned long long n = strtoull(s.c_str(), &end, 10);
  if (end == s.c_str()) return false;
  std::string suf = end;
  unsigned long long mul = 1;
  if (suf == "k" || suf == "kb") mul = 1024ULL;
  else if (suf == "m" || suf == "mb") mul = 1024ULL * 1024;
  else if (suf == "g" || suf == "gb") mul = 1024ULL * 1024 * 1024;
  else if (!suf.empty()) return false;
  v = n * mul;
  return true;
}

struct LzmaParams { unsigned long long dict; int lc, lp, pb; };

static bool ParseLzma(const Method &m, LzmaParams &p) {
  p.dict = 64ULL << 20; p.lc = 3; p.lp = 0; p.pb = 2;
  for (const std::string &param : m.params) {
    unsigned long long v = 0;
    if (param.size() > 1 && param[0] == 'd' && ParseMem(param.substr(1), v)) { p.dict = v; continue; }
    if (param.size() > 2 && param.compare(0, 2, "lc") == 0) { p.lc = atoi(param.c_str() + 2); continue; }
    if (param.size() > 2 && param.compare(0, 2, "lp") == 0) { p.lp = atoi(param.c_str() + 2); continue; }
    if (param.size() > 2 && param.compare(0, 2, "pb") == 0) { p.pb = atoi(param.c_str() + 2); continue; }
    if (ParseMem(param, v)) { p.dict = v; continue; }
  }
  return true;
}

static bool DecodeLzma(const unsigned char *in, size_t inSize, size_t outSize, std::vector<unsigned char> &out, const LzmaParams &par) {
  out.resize(outSize);
  CLzmaDec st;
  LzmaDec_Construct(&st);
  Byte props[5];
  props[0] = (Byte)((par.pb * 5 + par.lp) * 9 + par.lc);
  UInt32 d = (UInt32)(par.dict > 0xFFFFFFFFull ? 0xFFFFFFFFu : par.dict);
  if (d < (1u << 12)) d = (1u << 12);
  props[1] = (Byte)d; props[2] = (Byte)(d >> 8); props[3] = (Byte)(d >> 16); props[4] = (Byte)(d >> 24);
  if (LzmaDec_Allocate(&st, props, 5, &g_Alloc) != SZ_OK) { printf("  LZMA alloc failed\n"); return false; }
  LzmaDec_Init(&st);
  SizeT srcLen = inSize, dstLen = outSize;
  ELzmaStatus status;
  SRes res = LzmaDec_DecodeToBuf(&st, out.data(), &dstLen, in, &srcLen, LZMA_FINISH_END, &status);
  LzmaDec_Free(&st, &g_Alloc);
  if (res != SZ_OK || dstLen != outSize) {
    printf("  LZMA decode failed: res=%d dst=%u/%u status=%d\n", (int)res, (unsigned)dstLen, (unsigned)outSize, (int)status);
    return false;
  }
  return true;
}

static bool DecompressBlock(const std::string &method, const unsigned char *in, size_t inSize, size_t outSize, std::vector<unsigned char> &out) {
  std::vector<Method> stages = ParseChain(method);
  if (stages.empty()) return false;
  std::vector<unsigned char> cur;
  if (stages.size() == 1) {
    if (stages[0].name == "storing" || stages[0].name == "copy") { out.assign(in, in + inSize); return outSize == inSize; }
    if (stages[0].name == "lzma") { LzmaParams p; ParseLzma(stages[0], p); return DecodeLzma(in, inSize, outSize, out, p); }
    printf("  unsupported method stage '%s'\n", stages[0].name.c_str());
    return false;
  }
  printf("  chain unsupported in probe: %s\n", method.c_str());
  return false;
}

struct BlockDesc {
  unsigned long long type = 0;
  std::string compressor;
  unsigned long long pos = 0, origSize = 0, compSize = 0;
  unsigned crc = 0;
};

static bool ReadBlockDesc(Cursor &c, BlockDesc &b) {
  b.type = c.ReadNumber();
  b.compressor = c.ReadString();
  b.pos = c.ReadNumber();
  b.origSize = c.ReadNumber();
  b.compSize = c.ReadNumber();
  b.crc = c.ReadU32();
  return !c.bad;
}

int main(int argc, char **argv) {
  CrcGenerateTable();
  if (argc < 2) { printf("usage: arcinfo <file.arc> [-v]\n"); return 1; }
  bool verbose = (argc > 2);
  FILE *f = fopen(argv[1], "rb");
  if (!f) { printf("cannot open %s\n", argv[1]); return 1; }
  fseek(f, 0, SEEK_END);
  long long fsz = ftell(f);
  fseek(f, 0, SEEK_SET);
  std::vector<unsigned char> data((size_t)fsz);
  if (fread(data.data(), 1, (size_t)fsz, f) != (size_t)fsz) { printf("read error\n"); return 1; }
  fclose(f);

  size_t window = (size_t)fsz < 4096 ? (size_t)fsz : 4096;
  long long descrPos = -1;
  for (long long p = fsz - 4; p >= (long long)fsz - (long long)window; p--) {
    unsigned v = data[(size_t)p] | (data[(size_t)p + 1] << 8) | (data[(size_t)p + 2] << 16) | ((unsigned)data[(size_t)p + 3] << 24);
    if (v == SIG) { descrPos = p; break; }
  }
  if (descrPos < 0) { printf("not a FreeArc archive\n"); return 1; }

  size_t descLen = (size_t)(fsz - descrPos) - 4;
  unsigned descCrc = data[(size_t)fsz - 4] | (data[(size_t)fsz - 3] << 8) | (data[(size_t)fsz - 2] << 16) | ((unsigned)data[(size_t)fsz - 1] << 24);
  unsigned calcCrc = CrcCalc(data.data() + descrPos, descLen);
  printf("archive size      : %lld\n", fsz);
  printf("footer descriptor : @%lld  len=%u  crc=%s\n", descrPos, (unsigned)descLen, calcCrc == descCrc ? "OK" : "BAD");

  Cursor dc(data.data() + descrPos, descLen);
  unsigned sign = dc.ReadU32();
  BlockDesc footerDesc;
  footerDesc.type = dc.ReadNumber();
  footerDesc.compressor = dc.ReadString();
  footerDesc.origSize = dc.ReadNumber();
  footerDesc.compSize = dc.ReadNumber();
  footerDesc.crc = dc.ReadU32();
  printf("footer type=%llu comp=%s orig=%llu comp=%llu crc=%08x sign=%08x\n",
         footerDesc.type, footerDesc.compressor.c_str(), footerDesc.origSize, footerDesc.compSize, footerDesc.crc, sign);

  unsigned long long footerPos = (unsigned long long)descrPos - footerDesc.compSize;
  std::vector<unsigned char> footer;
  if (!DecompressBlock(footerDesc.compressor, data.data() + footerPos, (size_t)footerDesc.compSize, (size_t)footerDesc.origSize, footer)) {
    printf("footer decompression failed\n");
    return 1;
  }
  unsigned fcrc = CrcCalc(footer.data(), footer.size());
  printf("footer crc        : %s (calc %08x, want %08x)\n", fcrc == footerDesc.crc ? "OK" : "BAD", fcrc, footerDesc.crc);

  Cursor fc(footer.data(), footer.size());
  unsigned long long numBlocks = fc.ReadNumber();
  std::vector<BlockDesc> ctrl(numBlocks);
  for (auto &b : ctrl) { if (!ReadBlockDesc(fc, b)) { printf("bad footer descriptor\n"); return 1; } }
  unsigned long long arcLocked = fc.ReadU8();
  unsigned long long cmtLen = fc.ReadNumber();
  std::string comment;
  for (unsigned long long i = 0; i < cmtLen && !fc.Eof(); i++) { unsigned v = fc.ReadU32(); if (v) comment += (char)v; }
  printf("control blocks    : %llu, locked=%llu, commentLen=%llu ('%s')\n", numBlocks, arcLocked, cmtLen, comment.c_str());

  for (unsigned long long i = 0; i < numBlocks; i++) {
    BlockDesc &b = ctrl[i];
    b.pos = footerPos - b.pos;
    printf("  ctrl[%llu]: type=%llu comp=%s pos=%llu orig=%llu comp=%llu crc=%08x\n",
           i, b.type, b.compressor.c_str(), b.pos, b.origSize, b.compSize, b.crc);
  }

  for (unsigned long long i = 0; i < numBlocks; i++) {
    BlockDesc &b = ctrl[i];
    if (b.type == 0) {  // header
      printf("HEADER block content: %.*s\n", (int)b.origSize, (const char *)0);
    }
    if (b.type != 3) continue;  // DIR
    std::vector<unsigned char> dir;
    if (!DecompressBlock(b.compressor, data.data() + b.pos, (size_t)b.compSize, (size_t)b.origSize, dir)) {
      printf("dir block decompression failed\n");
      continue;
    }
    unsigned dcrc = CrcCalc(dir.data(), dir.size());
    printf("DIR block @%llu: orig=%llu comp=%llu crc=%s\n", b.pos, b.origSize, b.compSize, dcrc == b.crc ? "OK" : "BAD");
    Cursor c(dir.data(), dir.size());
    unsigned long long nBlocks = c.ReadNumber();
    std::vector<unsigned long long> counts(nBlocks), offs(nBlocks), csz(nBlocks);
    std::vector<std::string> comps(nBlocks);
    for (auto &x : counts) x = c.ReadNumber();
    for (auto &x : comps) x = c.ReadString();
    for (auto &x : offs) x = c.ReadNumber();
    for (auto &x : csz) x = c.ReadNumber();
    unsigned long long total = 0;
    for (unsigned long long k = 0; k < nBlocks; k++) {
      total += counts[k];
      printf("  data[%llu]: files=%llu comp=%s orig? pos=%llu compsize=%llu\n",
             k, counts[k], comps[k].c_str(), b.pos - offs[k], csz[k]);
    }
    unsigned long long nDirs = c.ReadNumber();
    std::vector<std::string> dirs(nDirs);
    for (auto &d : dirs) d = c.ReadString();
    std::vector<std::string> names(total);
    for (auto &n : names) n = c.ReadString();
    std::vector<unsigned long long> dirNums(total), sizes(total);
    for (auto &x : dirNums) x = c.ReadNumber();
    for (auto &x : sizes) x = c.ReadNumber();
    std::vector<unsigned> times(total), crcs(total);
    for (auto &x : times) x = c.ReadU32();
    std::vector<unsigned char> isdir(total);
    for (auto &x : isdir) x = c.ReadU8();
    for (auto &x : crcs) x = c.ReadU32();
    printf("  dirs=%llu files=%llu\n", nDirs, total);
    for (unsigned long long k = 0; k < total; k++) {
      std::string full = (dirNums[k] < dirs.size() ? dirs[(size_t)dirNums[k]] : std::string());
      if (!full.empty()) full += "/";
      full += names[(size_t)k];
      printf("    %-6s %10llu  %s  crc=%08x\n", isdir[k] ? "DIR" : "FILE", sizes[(size_t)k], full.c_str(), crcs[(size_t)k]);
    }
    printf("  remaining bytes in dir block: %d\n", (int)(c.end - c.p));
    if (verbose) {
      printf("  tail hex:");
      for (const unsigned char *q = c.p; q < c.end; q++) printf(" %02x", *q);
      printf("\n");
    }
  }
  return 0;
}
