#include "audio_rec.h"
#include <M5Unified.h>
#include <driver/i2s.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <math.h>
#include <string.h>

// ============================================================================
//  ES7210 初始化与模拟 PGA 控制 (I2C 0x40 on M5.In_I2C)
// ============================================================================
struct Es7210Reg { uint8_t reg, val; };

static int s_gain_idx = REC_DEFAULT_GAIN_IDX;

static bool es7210_wr(uint8_t reg, uint8_t val)
{
  return M5.In_I2C.writeRegister8(ES7210_ADDR, reg, val, 400000);
}

static bool es7210_init(int gain_idx)
{
  if (gain_idx < 0 || gain_idx >= N_MIC_GAINS) gain_idx = 1;
  s_gain_idx = gain_idx;
  const uint8_t pga = MIC_GAIN_PRESETS[gain_idx].reg_val;

  if (!es7210_wr(0x00, 0xFF)) return false; // 软复位并探测芯片应答
  delay(10);

  const Es7210Reg seq[] = {
    { 0x00, 0x41 }, // RESET_CTL
    { 0x01, 0x1F }, // CLK_ON_OFF
    { 0x06, 0x00 }, // DIGITAL_PDN
    { 0x07, 0x20 }, // ADC_OSR
    { 0x08, 0x10 }, // MODE_CFG (I2S Slave)
    { 0x09, 0x30 }, // TCT0_CHPINI
    { 0x0A, 0x30 }, // TCT1_CHPINI
    { 0x20, 0x0A }, // ADC34_HPF2
    { 0x21, 0x2A }, // ADC34_HPF1
    { 0x22, 0x0A }, // ADC12_HPF2 (内建去直流高通)
    { 0x23, 0x2A }, // ADC12_HPF1
    { 0x02, 0xC1 }, // MAIN_CLK (DLL_EN + CLK_DOUBLER, ADC_DIV=1)
    { 0x04, 0x01 }, // LRCK_DIVH (0x0100 = 256, 匹配 I2S_MCLK_MULTIPLE_256)
    { 0x05, 0x00 }, // LRCK_DIVL
    { 0x11, 0x60 }, // SDP_INTERFACE1: 16-bit 标准 I2S
    { 0x40, 0x42 }, // ANALOG_SYS
    { 0x41, 0x70 }, // MICBIAS12
    { 0x42, 0x70 }, // MICBIAS34
    { 0x43, pga  }, // MIC1_GAIN (Left)
    { 0x44, pga  }, // MIC2_GAIN (Right)
    { 0x45, 0x00 }, // MIC3_GAIN (off)
    { 0x46, 0x00 }, // MIC4_GAIN (off)
    { 0x47, 0x00 }, // MIC1_LP
    { 0x48, 0x00 }, // MIC2_LP
    { 0x49, 0x00 }, // MIC3_LP
    { 0x4A, 0x00 }, // MIC4_LP
    { 0x4B, 0x00 }, // MIC12_PDN (power up MIC1 & MIC2)
    { 0x4C, 0xFF }, // MIC34_PDN (power down MIC3 & MIC4)
    { 0x01, 0x14 }, // CLK_ON_OFF (开启 ADC12 时钟)
  };
  for (const auto& r : seq) {
    if (!es7210_wr(r.reg, r.val)) return false;
  }
  return true;
}

bool audio_rec_set_gain(int preset_idx)
{
  if (preset_idx < 0 || preset_idx >= N_MIC_GAINS) return false;
  const uint8_t pga = MIC_GAIN_PRESETS[preset_idx].reg_val;
  const bool ok1 = es7210_wr(0x43, pga);
  const bool ok2 = es7210_wr(0x44, pga);
  if (ok1 && ok2) {
    s_gain_idx = preset_idx;
    return true;
  }
  return false;
}

int audio_rec_gain_idx() { return s_gain_idx; }

// ============================================================================
//  无锁/临界区保护 SPSC 环形缓冲 (优先分配于 CoreS3 8MB PSRAM)
// ============================================================================
static constexpr i2s_port_t I2S_PORT = I2S_NUM_1;

static uint8_t*      s_ring      = nullptr;
static size_t        s_ring_cap  = 0;
static volatile size_t s_head    = 0;
static volatile size_t s_tail    = 0;
static volatile uint32_t s_drop  = 0;
static volatile bool s_capturing = false;

static portMUX_TYPE s_ring_mux  = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE s_meter_mux = portMUX_INITIALIZER_UNLOCKED;
static AudioMeter   s_meter;

static size_t ring_used_unlocked()
{
  if (s_head >= s_tail) return s_head - s_tail;
  return s_ring_cap - (s_tail - s_head);
}

static void ring_push(const uint8_t* src, size_t len)
{
  if (!s_ring || s_ring_cap == 0 || len == 0) return;
  // 按立体声帧 (4 字节) 对齐, 防止丢帧时左右声道错位
  len &= ~((size_t)3U);
  if (len == 0) return;

  portENTER_CRITICAL(&s_ring_mux);
  const size_t used = ring_used_unlocked();
  const size_t free_bytes = (s_ring_cap - 4U > used) ? ((s_ring_cap - 4U) - used) : 0U;
  if (len > free_bytes) {
    s_drop += (uint32_t)len;
    portEXIT_CRITICAL(&s_ring_mux);
    return;
  }
  const size_t first = (s_ring_cap - s_head < len) ? (s_ring_cap - s_head) : len;
  memcpy(s_ring + s_head, src, first);
  if (len > first) {
    memcpy(s_ring, src + first, len - first);
  }
  s_head = (s_head + len) % s_ring_cap;
  portEXIT_CRITICAL(&s_ring_mux);
}

size_t audio_rec_available()
{
  portENTER_CRITICAL(&s_ring_mux);
  const size_t u = ring_used_unlocked();
  portEXIT_CRITICAL(&s_ring_mux);
  return u;
}

size_t audio_rec_read(uint8_t* dst, size_t max_bytes)
{
  if (!dst || !s_ring || max_bytes == 0) return 0;
  max_bytes &= ~((size_t)3U);
  if (max_bytes == 0) return 0;

  portENTER_CRITICAL(&s_ring_mux);
  const size_t used = ring_used_unlocked();
  const size_t take = (used < max_bytes) ? used : max_bytes;
  if (take > 0) {
    const size_t first = (s_ring_cap - s_tail < take) ? (s_ring_cap - s_tail) : take;
    memcpy(dst, s_ring + s_tail, first);
    if (take > first) {
      memcpy(dst + first, s_ring, take - first);
    }
    s_tail = (s_tail + take) % s_ring_cap;
  }
  portEXIT_CRITICAL(&s_ring_mux);
  return take;
}

uint32_t audio_rec_dropped_bytes() { return s_drop; }
size_t   audio_rec_ring_capacity() { return s_ring_cap; }

void audio_rec_start_capture()
{
  portENTER_CRITICAL(&s_ring_mux);
  s_head      = 0;
  s_tail      = 0;
  s_drop      = 0;
  s_capturing = true;
  portEXIT_CRITICAL(&s_ring_mux);

  audio_rec_reset_clip_counter();
}

void audio_rec_stop_capture()
{
  portENTER_CRITICAL(&s_ring_mux);
  s_capturing = false;
  portEXIT_CRITICAL(&s_ring_mux);
}

bool audio_rec_is_capturing() { return s_capturing; }

AudioMeter audio_rec_meter()
{
  AudioMeter m;
  portENTER_CRITICAL(&s_meter_mux);
  m = s_meter;
  portEXIT_CRITICAL(&s_meter_mux);
  return m;
}

void audio_rec_reset_clip_counter()
{
  portENTER_CRITICAL(&s_meter_mux);
  s_meter.clip_events = 0;
  s_meter.clip_recent = false;
  portEXIT_CRITICAL(&s_meter_mux);
}

// ============================================================================
//  Core 0 高优先级 I2S RX 采集任务
// ============================================================================
static int16_t s_rx_blk[512 * 2]; // 512 立体声帧 = 2048 字节 (~10.67 ms @ 48 kHz)

static void rx_task(void*)
{
  // 丢弃上电前 ~100 ms 瞬态帧
  for (int i = 0; i < 10; i++) {
    size_t got = 0;
    i2s_read(I2S_PORT, s_rx_blk, sizeof(s_rx_blk), &got, pdMS_TO_TICKS(100));
  }

  for (;;) {
    size_t got_bytes = 0;
    if (i2s_read(I2S_PORT, s_rx_blk, sizeof(s_rx_blk), &got_bytes, pdMS_TO_TICKS(200)) != ESP_OK
        || got_bytes < 4) {
      continue;
    }

    if (s_capturing) {
      ring_push((const uint8_t*)s_rx_blk, got_bytes);
    }

    // 实时计算双声道 RMS (dBFS)、峰值与削顶
    const size_t frames = got_bytes / 4U;
    double   sum_l = 0.0, sum_r = 0.0;
    int16_t  pk_l  = 0,   pk_r  = 0;
    uint32_t clips = 0;

    for (size_t i = 0; i < frames; i++) {
      const int32_t l  = s_rx_blk[i * 2];
      const int32_t r  = s_rx_blk[i * 2 + 1];
      const int32_t al = (l < 0) ? -l : l;
      const int32_t ar = (r < 0) ? -r : r;
      sum_l += (double)l * (double)l;
      sum_r += (double)r * (double)r;
      if (al > pk_l) pk_l = (int16_t)((al > 32767) ? 32767 : al);
      if (ar > pk_r) pk_r = (int16_t)((ar > 32767) ? 32767 : ar);
      if (al >= CLIP_THRESHOLD || ar >= CLIP_THRESHOLD) clips++;
    }

    const double rms_l = sqrt(sum_l / (double)frames);
    const double rms_r = sqrt(sum_r / (double)frames);
    const float  db_l  = (rms_l > 1e-3) ? (float)(20.0 * log10(rms_l / 32768.0)) : -99.0f;
    const float  db_r  = (rms_r > 1e-3) ? (float)(20.0 * log10(rms_r / 32768.0)) : -99.0f;

    portENTER_CRITICAL(&s_meter_mux);
    s_meter.l_dbfs       = db_l;
    s_meter.r_dbfs       = db_r;
    s_meter.peak_l       = pk_l;
    s_meter.peak_r       = pk_r;
    s_meter.clip_recent  = (clips > 0);
    s_meter.clip_events += clips;
    portEXIT_CRITICAL(&s_meter_mux);
  }
}

bool audio_rec_begin()
{
  // 分配环形缓冲 (优先 PSRAM 1 MB, 无 PSRAM 时降级内部 SRAM 64 KB)
  const size_t want_bytes = ((size_t)REC_RING_KB * 1024U) & ~((size_t)3U);
  s_ring = (uint8_t*)heap_caps_malloc(want_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (s_ring) {
    s_ring_cap = want_bytes;
  } else {
    const size_t fallback = 64U * 1024U;
    s_ring = (uint8_t*)heap_caps_malloc(fallback, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_ring_cap = s_ring ? fallback : 0;
  }
  if (!s_ring) return false;

  if (!es7210_init(REC_DEFAULT_GAIN_IDX)) return false;

  i2s_driver_uninstall(I2S_PORT);
  i2s_config_t cfg = {};
  cfg.mode                 = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX);
  cfg.sample_rate          = REC_SR;
  cfg.bits_per_sample      = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format       = I2S_CHANNEL_FMT_RIGHT_LEFT; // 立体声: L=MIC1, R=MIC2
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags     = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count        = 8;
  cfg.dma_buf_len          = 512;
  cfg.use_apll             = false;
  cfg.fixed_mclk           = 0;
  cfg.mclk_multiple        = I2S_MCLK_MULTIPLE_256;      // 12.288 MHz @ 48 kHz
  if (i2s_driver_install(I2S_PORT, &cfg, 0, nullptr) != ESP_OK) return false;

  i2s_pin_config_t pins;
  memset(&pins, ~0u, sizeof(pins));
  pins.mck_io_num   = PIN_I2S_MCK;
  pins.bck_io_num   = PIN_I2S_BCK;
  pins.ws_io_num    = PIN_I2S_WS;
  pins.data_out_num = I2S_PIN_NO_CHANGE;
  pins.data_in_num  = PIN_I2S_DIN;
  if (i2s_set_pin(I2S_PORT, &pins) != ESP_OK) return false;

  // 固定在 Core 0 专注 I2S 采集, Core 1 专注 SD 卡写盘与 LCD 触控界面
  xTaskCreatePinnedToCore(rx_task, "audio_rx", 4096, nullptr, 5, nullptr, 0);
  return true;
}
