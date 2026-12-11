#pragma once
#include <Arduino.h>
#include <stdint.h>

// ============================================================================
//  M5Stack CoreS3 双麦 SD 卡 WAV 录音机 — 硬件与参数配置
//  参考官方资料: https://docs.m5stack.com/en/core/CoreS3
//
//  硬件资源:
//    - MCU    : ESP32-S3 (16 MB Flash, 8 MB QSPI PSRAM)
//    - Codec  : ES7210 4ch ADC (I2C 0x40 on Internal I2C SDA=12/SCL=11)
//               MIC1 (Left) + MIC2 (Right) 双硅麦立体声输入
//    - I2S RX : I2S_NUM_1 (MCK=GPIO0, BCK=GPIO34, WS=GPIO33, DIN=GPIO14)
//    - SD Card: SPI2/FSPI (SCK=GPIO36, MISO=GPIO35, MOSI=GPIO37, CS=GPIO4)
//               注: 与 LCD 共用 SPI2 总线, 统一在 Core 1 主循环顺序访问避免总线冲突
// ============================================================================

static constexpr const char* FW_VERSION = "1.0.0";

// ---- 音频采集参数 (48 kHz / 16-bit / Stereo WAV) ----
#ifndef REC_SAMPLE_RATE
#define REC_SAMPLE_RATE 48000
#endif
static constexpr uint32_t REC_SR       = REC_SAMPLE_RATE;
static constexpr uint16_t REC_CHANNELS = 2;  // 立体声: L=MIC1, R=MIC2
static constexpr uint16_t REC_BITS     = 16; // 16-bit signed PCM

// ---- ES7210 与 I2S 引脚 (CoreS3 原理图) ----
static constexpr uint8_t ES7210_ADDR  = 0x40;
static constexpr int     PIN_I2S_MCK  = 0;
static constexpr int     PIN_I2S_BCK  = 34;
static constexpr int     PIN_I2S_WS   = 33;
static constexpr int     PIN_I2S_DIN  = 14;

// ---- microSD SPI 引脚 (CoreS3 原理图, 与 LCD 共用默认 SPI) ----
static constexpr int PIN_SD_SCK  = 36;
static constexpr int PIN_SD_MISO = 35;
static constexpr int PIN_SD_MOSI = 37;
static constexpr int PIN_SD_CS   = 4;

#ifndef SD_SPI_FREQ
#define SD_SPI_FREQ 16000000
#endif

// ---- ES7210 模拟 PGA 增益档位表 (0x43/0x44: bit4=PGA_EN, bit[3:0]=gain code) ----
// ES7210 datasheet gain codes: 0x06=+18dB, 0x08=+24dB, 0x0A=+30dB, 0x0B=+33dB
struct MicGainPreset {
  uint8_t     reg_val;
  int8_t      db;
  const char* label;
};

static const MicGainPreset MIC_GAIN_PRESETS[] = {
  { 0x16, 18, "+18dB" },
  { 0x18, 24, "+24dB" },
  { 0x1A, 30, "+30dB" },
  { 0x1B, 33, "+33dB" },
};
static constexpr int N_MIC_GAINS = (int)(sizeof(MIC_GAIN_PRESETS) / sizeof(MIC_GAIN_PRESETS[0]));

#ifndef REC_DEFAULT_GAIN_IDX
#define REC_DEFAULT_GAIN_IDX 1 // 默认 +24 dB, 兼顾灵敏度与近场大音量不削顶余量
#endif

// ---- PSRAM 环形缓冲与 SD 写入块大小 ----
#ifndef REC_RING_KB
#define REC_RING_KB 1024 // 1 MB PSRAM 缓冲 ≈ 5.46 秒 @ 48kHz 16-bit Stereo
#endif
static constexpr size_t SD_WRITE_CHUNK = 16384; // 每次向 SD 写入 16 KB (约 85 ms 音频)
static constexpr int    CLIP_THRESHOLD = 32000; // 削顶告警门限 (~ -0.2 dBFS)
