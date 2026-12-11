#include "sd_wav.h"
#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool     s_spi_inited   = false;
static bool     s_sd_ok        = false;
static File     s_file;
static bool     s_open         = false;
static uint32_t s_data_bytes   = 0;
static char     s_cur_path[64] = {};
static char     s_next_name[32] = {};

static void put_u32_le(uint8_t* p, uint32_t v)
{
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
  p[2] = (uint8_t)((v >> 16) & 0xFFu);
  p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_u16_le(uint8_t* p, uint16_t v)
{
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void build_wav_header(uint8_t hdr[44], uint32_t data_bytes)
{
  const uint32_t byte_rate   = REC_SR * REC_CHANNELS * (REC_BITS / 8U);
  const uint16_t block_align = REC_CHANNELS * (REC_BITS / 8U);

  memset(hdr, 0, 44);
  memcpy(hdr + 0,  "RIFF", 4);
  put_u32_le(hdr + 4, 36U + data_bytes);
  memcpy(hdr + 8,  "WAVE", 4);
  memcpy(hdr + 12, "fmt ", 4);
  put_u32_le(hdr + 16, 16U);          // PCM fmt chunk size
  put_u16_le(hdr + 20, 1U);           // AudioFormat = 1 (PCM)
  put_u16_le(hdr + 22, REC_CHANNELS); // Stereo = 2
  put_u32_le(hdr + 24, REC_SR);       // 48000 Hz
  put_u32_le(hdr + 28, byte_rate);    // 192000 B/s
  put_u16_le(hdr + 32, block_align);  // 4 B/frame
  put_u16_le(hdr + 34, REC_BITS);     // 16 bit
  memcpy(hdr + 36, "data", 4);
  put_u32_le(hdr + 40, data_bytes);
}

static void sanitize_name(const char* src, char* dst, size_t dst_sz)
{
  size_t j = 0;
  for (size_t i = 0; src && src[i] && j + 1 < dst_sz; i++) {
    const char c = src[i];
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
        || (c >= '0' && c <= '9') || c == '_' || c == '-') {
      dst[j++] = c;
    }
  }
  dst[j] = '\0';
}

bool sd_wav_init()
{
  if (s_open) sd_wav_close();
  if (s_sd_ok) {
    SD.end();
    s_sd_ok = false;
  }
  if (!s_spi_inited) {
    // CoreS3 microSD 与 LCD 共用默认 SPI (SCK=36, MISO=35, MOSI=37, CS=4)
    SPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
    s_spi_inited = true;
  }
  s_sd_ok = SD.begin(PIN_SD_CS, SPI, SD_SPI_FREQ);
  if (s_sd_ok && !SD.exists("/rec")) {
    SD.mkdir("/rec");
  }
  return s_sd_ok;
}

bool sd_wav_ready() { return s_sd_ok; }

SdInfo sd_wav_info()
{
  SdInfo info;
  info.ready = s_sd_ok;
  if (!s_sd_ok) return info;

  const uint64_t total = SD.totalBytes();
  const uint64_t used  = SD.usedBytes();
  info.total_mb = (uint32_t)(total / (1024ULL * 1024ULL));
  info.free_mb  = (total > used) ? (uint32_t)((total - used) / (1024ULL * 1024ULL)) : 0U;

  File dir = SD.open("/rec");
  if (dir) {
    File f;
    while ((f = dir.openNextFile())) {
      if (!f.isDirectory()) info.rec_count++;
      f.close();
    }
    dir.close();
  }
  return info;
}

void sd_wav_set_next_name(const char* name)
{
  sanitize_name(name, s_next_name, sizeof(s_next_name));
}

static uint32_t find_next_rec_index()
{
  uint32_t max_idx = 0;
  File dir = SD.open("/rec");
  if (dir) {
    File f;
    while ((f = dir.openNextFile())) {
      const char* nm   = f.name();
      const char* base = strrchr(nm, '/');
      base = base ? (base + 1) : nm;
      if (strncmp(base, "REC_", 4) == 0 && base[4] >= '0' && base[4] <= '9') {
        const uint32_t v = (uint32_t)strtoul(base + 4, nullptr, 10);
        if (v > max_idx) max_idx = v;
      }
      f.close();
    }
    dir.close();
  }
  return max_idx + 1U;
}

bool sd_wav_open_new(char* out_path, size_t out_path_sz)
{
  if (!s_sd_ok) return false;
  if (s_open) sd_wav_close();
  if (!SD.exists("/rec")) SD.mkdir("/rec");

  if (s_next_name[0]) {
    snprintf(s_cur_path, sizeof(s_cur_path), "/rec/%s.wav", s_next_name);
    if (SD.exists(s_cur_path)) {
      for (uint32_t k = 1; k < 1000; k++) {
        snprintf(s_cur_path, sizeof(s_cur_path), "/rec/%s_%02lu.wav",
                 s_next_name, (unsigned long)k);
        if (!SD.exists(s_cur_path)) break;
      }
    }
    s_next_name[0] = '\0';
  } else {
    const uint32_t idx = find_next_rec_index();
    snprintf(s_cur_path, sizeof(s_cur_path), "/rec/REC_%04lu.wav", (unsigned long)idx);
  }

  s_file = SD.open(s_cur_path, FILE_WRITE);
  if (!s_file) {
    s_cur_path[0] = '\0';
    return false;
  }

  uint8_t hdr[44];
  build_wav_header(hdr, 0);
  if (s_file.write(hdr, 44) != 44) {
    s_file.close();
    s_cur_path[0] = '\0';
    return false;
  }

  s_data_bytes = 0;
  s_open       = true;
  if (out_path && out_path_sz) {
    snprintf(out_path, out_path_sz, "%s", s_cur_path);
  }
  return true;
}

size_t sd_wav_write(const uint8_t* data, size_t len)
{
  if (!s_open || !data || len == 0) return 0;
  const size_t w = s_file.write(data, len);
  s_data_bytes += (uint32_t)w;
  return w;
}

void sd_wav_sync_header()
{
  if (!s_open) return;
  const size_t pos = s_file.position();
  uint8_t hdr[44];
  build_wav_header(hdr, s_data_bytes);
  s_file.seek(0);
  s_file.write(hdr, 44);
  s_file.seek(pos);
  s_file.flush();
}

bool sd_wav_close()
{
  if (!s_open) return false;
  uint8_t hdr[44];
  build_wav_header(hdr, s_data_bytes);
  s_file.seek(0);
  const bool ok = (s_file.write(hdr, 44) == 44);
  s_file.flush();
  s_file.close();
  s_open = false;
  return ok;
}

bool        sd_wav_is_open()      { return s_open; }
uint32_t    sd_wav_data_bytes()   { return s_data_bytes; }
const char* sd_wav_current_path() { return s_cur_path; }

// ---- 串口免拔卡文件导出 (@LS / @GET=<file> / @RM=<file>) ----
static bool resolve_rec_path(const char* in, char* out, size_t out_sz)
{
  if (!in || !in[0] || !out || out_sz < 8) return false;
  if (strstr(in, "..") != nullptr) return false;
  if (strncmp(in, "/rec/", 5) == 0) {
    if (!in[5] || strchr(in + 5, '/') != nullptr) return false;
    snprintf(out, out_sz, "%s", in);
  } else {
    if (strchr(in, '/') != nullptr) return false;
    snprintf(out, out_sz, "/rec/%s", in);
  }
  return true;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t len)
{
  crc = ~crc;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) {
      crc = (crc >> 1) ^ (0xEDB88320u & (-(int32_t)(crc & 1u)));
    }
  }
  return ~crc;
}

static size_t b64_encode(const uint8_t* in, size_t len, char* out)
{
  static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t j = 0;
  for (size_t i = 0; i < len; i += 3) {
    const uint32_t a = in[i];
    const uint32_t b = (i + 1 < len) ? in[i + 1] : 0;
    const uint32_t c = (i + 2 < len) ? in[i + 2] : 0;
    const uint32_t v = (a << 16) | (b << 8) | c;
    out[j++] = T[(v >> 18) & 0x3F];
    out[j++] = T[(v >> 12) & 0x3F];
    out[j++] = (i + 1 < len) ? T[(v >> 6) & 0x3F] : '=';
    out[j++] = (i + 2 < len) ? T[v & 0x3F] : '=';
  }
  return j;
}

static void serial_write_all(const uint8_t* p, size_t n)
{
  size_t off = 0;
  uint32_t stalled = 0;
  while (off < n) {
    const size_t w = Serial.write(p + off, n - off);
    if (w > 0) {
      off += w;
      stalled = 0;
    } else {
      delay(1);
      if (++stalled > 2000U) break; // 2s 无主机读取则放弃防止死锁
    }
  }
}

void sd_wav_list_serial()
{
  if (!s_sd_ok) {
    Serial.println("ERR,no_sd");
    return;
  }
  Serial.println("LS,BEGIN");
  uint32_t count = 0;
  File dir = SD.open("/rec");
  if (dir) {
    File f;
    while ((f = dir.openNextFile())) {
      if (!f.isDirectory()) {
        const char* nm   = f.name();
        const char* base = strrchr(nm, '/');
        base = base ? (base + 1) : nm;
        Serial.printf("FILE,/rec/%s,%lu\n", base, (unsigned long)f.size());
        count++;
      }
      f.close();
    }
    dir.close();
  }
  Serial.printf("LS,END,count=%lu\n", (unsigned long)count);
}

bool sd_wav_dump_serial(const char* name_or_path)
{
  if (!s_sd_ok) {
    Serial.println("ERR,no_sd");
    return false;
  }
  char path[96];
  if (!resolve_rec_path(name_or_path, path, sizeof(path))) {
    Serial.println("ERR,bad_path");
    return false;
  }
  File f = SD.open(path, FILE_READ);
  if (!f || f.isDirectory()) {
    if (f) f.close();
    Serial.printf("ERR,not_found,%s\n", path);
    return false;
  }

  const uint32_t total = (uint32_t)f.size();
  Serial.printf("GET,BEGIN,path=%s,size=%lu\n", path, (unsigned long)total);

  uint8_t  raw[240];   // 240 字节 = 320 字符 Base64 (3 的倍数, 中间块无填充)
  char     line[324];
  uint32_t sent = 0;
  uint32_t crc  = 0;
  uint32_t blk  = 0;

  while (true) {
    const int r = f.read(raw, sizeof(raw));
    if (r <= 0) break;
    crc = crc32_update(crc, raw, (size_t)r);
    const size_t n = b64_encode(raw, (size_t)r, line);
    line[n] = '\n';
    serial_write_all((const uint8_t*)line, n + 1);
    sent += (uint32_t)r;
    if ((++blk & 0x0Fu) == 0) delay(1); // 每 ~3.8KB 让出 1ms 保证 USB CDC 稳定排空
  }
  f.close();

  Serial.flush();
  delay(20);
  Serial.printf("GET,END,bytes=%lu,crc32=%08lx\n", (unsigned long)sent, (unsigned long)crc);
  return (sent == total);
}

bool sd_wav_read_chunk_serial(const char* args)
{
  // args: "<name_or_path>,<offset>,<len>" (len 限 1..1536 字节, 单帧 CRC32 校验防 USB CDC 丢包)
  if (!s_sd_ok) {
    Serial.println("ERR,no_sd");
    return false;
  }
  const char* c1 = args ? strchr(args, ',') : nullptr;
  const char* c2 = c1 ? strchr(c1 + 1, ',') : nullptr;
  if (!c1 || !c2) {
    Serial.println("ERR,bad_args");
    return false;
  }

  char name_part[80];
  const size_t nlen = (size_t)(c1 - args);
  if (nlen == 0 || nlen >= sizeof(name_part)) {
    Serial.println("ERR,bad_path");
    return false;
  }
  memcpy(name_part, args, nlen);
  name_part[nlen] = '\0';

  char path[96];
  if (!resolve_rec_path(name_part, path, sizeof(path))) {
    Serial.println("ERR,bad_path");
    return false;
  }

  const uint32_t offset = (uint32_t)strtoul(c1 + 1, nullptr, 10);
  uint32_t       req    = (uint32_t)strtoul(c2 + 1, nullptr, 10);
  if (req == 0 || req > 1536U) req = 1536U;

  File f = SD.open(path, FILE_READ);
  if (!f || f.isDirectory()) {
    if (f) f.close();
    Serial.printf("ERR,not_found,%s\n", path);
    return false;
  }

  const uint32_t fsize = (uint32_t)f.size();
  static uint8_t raw[1536];
  static char    b64[2056];
  int got = 0;
  if (offset < fsize && f.seek(offset)) {
    got = f.read(raw, req);
    if (got < 0) got = 0;
  }
  f.close();

  const uint32_t crc = crc32_update(0, raw, (size_t)got);
  const size_t   bl  = b64_encode(raw, (size_t)got, b64);
  b64[bl] = '\n';

  char hdr[96];
  const int hl = snprintf(hdr, sizeof(hdr), "CHUNK,%lu,%d,%lu,%08lx,",
                          (unsigned long)offset, got, (unsigned long)fsize, (unsigned long)crc);
  serial_write_all((const uint8_t*)hdr, (size_t)hl);
  serial_write_all((const uint8_t*)b64, bl + 1);
  Serial.flush();
  return true;
}

bool sd_wav_remove(const char* name_or_path)
{
  if (!s_sd_ok) {
    Serial.println("ERR,no_sd");
    return false;
  }
  char path[96];
  if (!resolve_rec_path(name_or_path, path, sizeof(path))) {
    Serial.println("ERR,bad_path");
    return false;
  }
  if (!SD.exists(path)) {
    Serial.printf("ERR,not_found,%s\n", path);
    return false;
  }
  if (SD.remove(path)) {
    Serial.printf("RM,OK,path=%s\n", path);
    return true;
  }
  Serial.printf("ERR,rm_failed,%s\n", path);
  return false;
}
