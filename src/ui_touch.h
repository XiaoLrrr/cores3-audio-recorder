#pragma once
#include <stdint.h>
#include "audio_rec.h"
#include "config.h"
#include "sd_wav.h"

// ============================================================================
//  CoreS3 320x240 触摸界面与串口控制
// ============================================================================

enum UiAction : uint8_t {
  ACT_NONE       = 0,
  ACT_TOGGLE_REC = 1, // 点击 REC/STOP 按钮
  ACT_START_REC  = 2, // 串口 'R'
  ACT_STOP_REC   = 3, // 串口 'S'
  ACT_CYCLE_GAIN = 4, // 点击 GAIN 按钮或串口 'G'
  ACT_REMOUNT_SD = 5, // 点击 SD 按钮或串口 'M'
  ACT_STATUS     = 6, // 串口 'D'
};

void     ui_init();
UiAction ui_poll();

// 绘制静态框架与动态数据区域 (防闪烁局部刷新)
void ui_draw_layout(bool audio_ok, const SdInfo& sd, bool recording, int gain_idx);
void ui_draw_status(bool recording, uint32_t elapsed_ms, const char* file_path,
                    uint32_t data_bytes, uint32_t dropped_bytes, const SdInfo& sd);
void ui_draw_meters(const AudioMeter& m, int gain_idx);
void ui_draw_buttons(bool recording, int gain_idx, bool sd_ok);
void ui_show_toast(const char* msg, uint16_t color);
