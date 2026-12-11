#pragma once
#include <stddef.h>
#include <stdint.h>
#include "config.h"

// ============================================================================
//  CoreS3 ES7210 双麦 I2S 采集 + PSRAM 零丢帧环形缓冲 + 实时电平统计
// ============================================================================

struct AudioMeter {
  float    l_dbfs      = -99.0f;
  float    r_dbfs      = -99.0f;
  int16_t  peak_l      = 0;
  int16_t  peak_r      = 0;
  uint32_t clip_events = 0;      // 累计削顶样点数 (录音开始时清零)
  bool     clip_recent = false;  // 最近一次窗口是否发生削顶
};

// 初始化 ES7210、I2S_NUM_1 RX 与 PSRAM 环形缓冲，并启动 Core 0 采集任务
bool audio_rec_begin();

// 设置/读取 ES7210 硬件模拟 PGA 增益档位 (0..N_MIC_GAINS-1)
bool audio_rec_set_gain(int preset_idx);
int  audio_rec_gain_idx();

// 开始/停止向环形缓冲写入录音数据 (待机时仍保持实时电平表更新)
void audio_rec_start_capture();
void audio_rec_stop_capture();
bool audio_rec_is_capturing();

// 从环形缓冲读取已采集的 PCM 字节流 (供 Core 1 主循环写入 SD 卡)
size_t   audio_rec_available();
size_t   audio_rec_read(uint8_t* dst, size_t max_bytes);
uint32_t audio_rec_dropped_bytes();
size_t   audio_rec_ring_capacity();

// 读取实时电平与削顶统计 (线程安全)
AudioMeter audio_rec_meter();
void       audio_rec_reset_clip_counter();
