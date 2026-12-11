#include "ui_touch.h"
#include <Arduino.h>
#include <M5Unified.h>
#include <stdio.h>
#include <string.h>

// ---- 底部 3 颗大触摸按钮几何区域 (320x240 屏幕) ----
struct RectBtn { int x, y, w, h; };
static constexpr RectBtn BTN_REC  = {   8, 182, 114, 50 };
static constexpr RectBtn BTN_GAIN = { 130, 182,  92, 50 };
static constexpr RectBtn BTN_SD   = { 230, 182,  82, 50 };

static float    s_peak_hold_l = -99.0f;
static float    s_peak_hold_r = -99.0f;
static uint32_t s_last_touch  = 0;

static bool hit_test(const RectBtn& b, int x, int y)
{
  return (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h);
}

void ui_init()
{
  M5.Display.setRotation(0); // CoreS3 ILI9342 原生 320x240 横屏为 rotation=0
  M5.Display.fillScreen(TFT_BLACK);
  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
}

static UiAction poll_serial()
{
  static bool   in_at  = false;
  static char   at_buf[96];
  static size_t at_len = 0;

  while (Serial.available()) {
    const char ch = (char)Serial.read();
    if (in_at) {
      if (ch == '\r' || ch == '\n') {
        at_buf[at_len] = '\0';
        in_at  = false;
        at_len = 0;
        if (strncmp(at_buf, "NAME=", 5) == 0) {
          sd_wav_set_next_name(at_buf + 5);
          Serial.printf("ACK,NAME=%s\n", at_buf + 5);
        } else if (strcmp(at_buf, "PING") == 0) {
          Serial.printf("PONG,fw=%s,sr=%lu,ch=%u,sd=%d,rec=%d,vbat=%ld\n",
                        FW_VERSION, (unsigned long)REC_SR, (unsigned)REC_CHANNELS,
                        (int)sd_wav_ready(), (int)audio_rec_is_capturing(),
                        (long)M5.Power.getBatteryVoltage());
        } else if (strcmp(at_buf, "LS") == 0) {
          if (audio_rec_is_capturing()) Serial.println("ERR,busy_recording");
          else                          sd_wav_list_serial();
        } else if (strncmp(at_buf, "GET=", 4) == 0) {
          if (audio_rec_is_capturing()) Serial.println("ERR,busy_recording");
          else                          sd_wav_dump_serial(at_buf + 4);
        } else if (strncmp(at_buf, "READ=", 5) == 0) {
          if (audio_rec_is_capturing()) Serial.println("ERR,busy_recording");
          else                          sd_wav_read_chunk_serial(at_buf + 5);
        } else if (strncmp(at_buf, "RM=", 3) == 0) {
          if (audio_rec_is_capturing()) Serial.println("ERR,busy_recording");
          else                          sd_wav_remove(at_buf + 3);
        }
      } else if (at_len + 1 < sizeof(at_buf)) {
        at_buf[at_len++] = ch;
      }
      continue;
    }
    if (ch == '@') {
      in_at  = true;
      at_len = 0;
      continue;
    }
    if (ch == '\r' || ch == '\n' || ch == ' ' || ch == '\t') continue;
    switch (ch) {
      case 'r': case 'R': return ACT_START_REC;
      case 's': case 'S': return ACT_STOP_REC;
      case 'g': case 'G': return ACT_CYCLE_GAIN;
      case 'm': case 'M': return ACT_REMOUNT_SD;
      case 'd': case 'D': return ACT_STATUS;
      default: break;
    }
  }
  return ACT_NONE;
}

UiAction ui_poll()
{
  M5.update();

  // 1) 触摸屏按钮检测 (防抖 260 ms)
  if (M5.Touch.getCount() > 0) {
    const auto t = M5.Touch.getDetail(0);
    if (t.wasPressed() && (millis() - s_last_touch >= 260U)) {
      s_last_touch = millis();
      if (hit_test(BTN_REC,  t.x, t.y)) return ACT_TOGGLE_REC;
      if (hit_test(BTN_GAIN, t.x, t.y)) return ACT_CYCLE_GAIN;
      if (hit_test(BTN_SD,   t.x, t.y)) return ACT_REMOUNT_SD;
    }
  }

  // 2) 串口指令
  return poll_serial();
}

static void draw_header(bool audio_ok)
{
  M5.Display.fillRect(0, 0, 320, 26, 0x10A2);
  M5.Display.setTextSize(2);
  M5.Display.setTextColor(TFT_WHITE, 0x10A2);
  M5.Display.setCursor(8, 5);
  M5.Display.print("CORES3 REC");

  M5.Display.setTextSize(1);
  M5.Display.setTextColor(audio_ok ? TFT_CYAN : TFT_RED, 0x10A2);
  M5.Display.setCursor(142, 9);
  M5.Display.printf("%lukHz ST", (unsigned long)(REC_SR / 1000UL));

  const int32_t mv  = M5.Power.getBatteryVoltage();
  const int32_t pct = M5.Power.getBatteryLevel();
  M5.Display.setTextColor(mv < 3500 ? TFT_RED : TFT_GREEN, 0x10A2);
  M5.Display.setCursor(214, 9);
  M5.Display.printf("%ldmV %ld%%", (long)mv, (long)pct);

  M5.Display.drawFastHLine(0, 26, 320, TFT_DARKGREY);
}

void ui_draw_buttons(bool recording, int gain_idx, bool sd_ok)
{
  M5.Display.drawFastHLine(0, 174, 320, TFT_DARKGREY);

  // REC / STOP 按钮
  const uint16_t rec_bg = recording ? TFT_RED : (sd_ok ? 0x04A0 : TFT_DARKGREY);
  M5.Display.fillRoundRect(BTN_REC.x, BTN_REC.y, BTN_REC.w, BTN_REC.h, 8, rec_bg);
  M5.Display.drawRoundRect(BTN_REC.x, BTN_REC.y, BTN_REC.w, BTN_REC.h, 8, TFT_WHITE);
  M5.Display.setTextSize(2);
  M5.Display.setTextColor(TFT_WHITE, rec_bg);
  M5.Display.setCursor(BTN_REC.x + (recording ? 22 : 26), BTN_REC.y + 17);
  M5.Display.print(recording ? "STOP" : "REC");

  // GAIN 按钮
  const uint16_t gain_bg = 0x19CE;
  M5.Display.fillRoundRect(BTN_GAIN.x, BTN_GAIN.y, BTN_GAIN.w, BTN_GAIN.h, 8, gain_bg);
  M5.Display.drawRoundRect(BTN_GAIN.x, BTN_GAIN.y, BTN_GAIN.w, BTN_GAIN.h, 8, TFT_CYAN);
  M5.Display.setTextSize(1);
  M5.Display.setTextColor(TFT_LIGHTGREY, gain_bg);
  M5.Display.setCursor(BTN_GAIN.x + 28, BTN_GAIN.y + 8);
  M5.Display.print("GAIN");
  M5.Display.setTextSize(2);
  M5.Display.setTextColor(TFT_WHITE, gain_bg);
  M5.Display.setCursor(BTN_GAIN.x + 14, BTN_GAIN.y + 24);
  M5.Display.print(MIC_GAIN_PRESETS[gain_idx].label);

  // SD 按钮
  const uint16_t sd_bg = sd_ok ? 0x2124 : 0x8200;
  M5.Display.fillRoundRect(BTN_SD.x, BTN_SD.y, BTN_SD.w, BTN_SD.h, 8, sd_bg);
  M5.Display.drawRoundRect(BTN_SD.x, BTN_SD.y, BTN_SD.w, BTN_SD.h, 8, sd_ok ? TFT_LIGHTGREY : TFT_YELLOW);
  M5.Display.setTextSize(1);
  M5.Display.setTextColor(TFT_LIGHTGREY, sd_bg);
  M5.Display.setCursor(BTN_SD.x + 18, BTN_SD.y + 10);
  M5.Display.print("REMOUNT");
  M5.Display.setTextSize(2);
  M5.Display.setTextColor(sd_ok ? TFT_GREEN : TFT_YELLOW, sd_bg);
  M5.Display.setCursor(BTN_SD.x + 28, BTN_SD.y + 25);
  M5.Display.print("SD");

  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
}

void ui_draw_layout(bool audio_ok, const SdInfo& sd, bool recording, int gain_idx)
{
  M5.Display.fillScreen(TFT_BLACK);
  draw_header(audio_ok);
  M5.Display.drawFastHLine(0, 84, 320, TFT_DARKGREY);
  ui_draw_buttons(recording, gain_idx, sd.ready);
}

void ui_draw_status(bool recording, uint32_t elapsed_ms, const char* file_path,
                    uint32_t data_bytes, uint32_t dropped_bytes, const SdInfo& sd)
{
  // 顺便刷新顶栏电量
  const int32_t mv  = M5.Power.getBatteryVoltage();
  const int32_t pct = M5.Power.getBatteryLevel();
  M5.Display.fillRect(212, 4, 106, 18, 0x10A2);
  M5.Display.setTextSize(1);
  M5.Display.setTextColor(mv < 3500 ? TFT_RED : TFT_GREEN, 0x10A2);
  M5.Display.setCursor(214, 9);
  M5.Display.printf("%ldmV %ld%%", (long)mv, (long)pct);

  M5.Display.fillRect(0, 28, 320, 54, TFT_BLACK);

  // 状态圆点 + 计时
  const uint32_t sec  = elapsed_ms / 1000U;
  const uint32_t tent = (elapsed_ms % 1000U) / 100U;
  if (recording) {
    M5.Display.fillCircle(16, 44, 7, TFT_RED);
    M5.Display.setTextSize(2);
    M5.Display.setTextColor(TFT_RED, TFT_BLACK);
    M5.Display.setCursor(30, 36);
    M5.Display.printf("%02lu:%02lu.%lu",
                      (unsigned long)(sec / 60U), (unsigned long)(sec % 60U), (unsigned long)tent);
  } else {
    M5.Display.fillCircle(16, 44, 7, TFT_GREEN);
    M5.Display.setTextSize(2);
    M5.Display.setTextColor(TFT_GREEN, TFT_BLACK);
    M5.Display.setCursor(30, 36);
    M5.Display.print("STANDBY");
  }

  // 右侧当前或上次文件名
  M5.Display.setTextSize(1);
  M5.Display.setTextColor(TFT_CYAN, TFT_BLACK);
  M5.Display.setCursor(148, 40);
  if (file_path && file_path[0]) {
    M5.Display.printf("%-26s", file_path);
  } else {
    M5.Display.print("Ready: /rec/REC_xxxx.wav");
  }

  // 第二行: 文件体积 / 丢帧 / SD 容量
  M5.Display.setCursor(10, 64);
  if (recording) {
    const float mb = (float)data_bytes / (1024.0f * 1024.0f);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.printf("Size: %.2f MB   ", mb);
    M5.Display.setTextColor(dropped_bytes ? TFT_RED : TFT_GREEN, TFT_BLACK);
    M5.Display.printf("Drop: %lu B   ", (unsigned long)dropped_bytes);
    M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    M5.Display.printf("Free: %luMB", (unsigned long)sd.free_mb);
  } else {
    if (sd.ready) {
      M5.Display.setTextColor(TFT_GREEN, TFT_BLACK);
      M5.Display.printf("SD OK  Free:%luMB/%luMB  Files:%lu",
                        (unsigned long)sd.free_mb, (unsigned long)sd.total_mb,
                        (unsigned long)sd.rec_count);
    } else {
      M5.Display.setTextColor(TFT_YELLOW, TFT_BLACK);
      M5.Display.print("NO SD CARD! Insert TF & tap SD");
    }
  }
  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
}

static void draw_vu_bar(int y, const char* lbl, float dbfs, float& peak_hold)
{
  if (dbfs > peak_hold) peak_hold = dbfs;
  else                  peak_hold -= 0.6f; // 缓慢衰减峰值保持线
  if (peak_hold < -60.0f) peak_hold = -60.0f;

  // 标签
  M5.Display.setTextSize(1);
  M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  M5.Display.setCursor(8, y + 4);
  M5.Display.print(lbl);

  // 电平条范围: -60 dBFS .. 0 dBFS
  const int bx = 56, bw = 186, bh = 14;
  float norm = (dbfs + 60.0f) / 60.0f;
  if (norm < 0.0f) norm = 0.0f;
  if (norm > 1.0f) norm = 1.0f;
  const int fill_w = (int)(norm * (float)bw);

  M5.Display.drawRect(bx - 1, y - 1, bw + 2, bh + 2, TFT_DARKGREY);
  M5.Display.fillRect(bx, y, bw, bh, 0x0841);

  // 分段着色: 绿 (-60..-12dB), 黄 (-12..-3dB), 红 (-3..0dB)
  const int w_green = (bw * 48) / 60;
  const int w_yel   = (bw * 57) / 60;
  if (fill_w > 0) {
    const int g = (fill_w < w_green) ? fill_w : w_green;
    M5.Display.fillRect(bx, y, g, bh, TFT_GREEN);
  }
  if (fill_w > w_green) {
    const int yy = (fill_w < w_yel) ? (fill_w - w_green) : (w_yel - w_green);
    M5.Display.fillRect(bx + w_green, y, yy, bh, TFT_YELLOW);
  }
  if (fill_w > w_yel) {
    M5.Display.fillRect(bx + w_yel, y, fill_w - w_yel, bh, TFT_RED);
  }

  // 峰值保持竖线
  float pnorm = (peak_hold + 60.0f) / 60.0f;
  if (pnorm < 0.0f) pnorm = 0.0f;
  if (pnorm > 1.0f) pnorm = 1.0f;
  const int px = bx + (int)(pnorm * (float)(bw - 1));
  M5.Display.drawFastVLine(px, y, bh, TFT_WHITE);

  // 数值显示
  M5.Display.fillRect(248, y, 70, bh, TFT_BLACK);
  M5.Display.setTextSize(1);
  M5.Display.setTextColor(dbfs > -3.0f ? TFT_RED : TFT_WHITE, TFT_BLACK);
  M5.Display.setCursor(250, y + 4);
  M5.Display.printf("%5.1f dB", dbfs);
}

void ui_draw_meters(const AudioMeter& m, int gain_idx)
{
  draw_vu_bar(94,  "L MIC1", m.l_dbfs, s_peak_hold_l);
  draw_vu_bar(118, "R MIC2", m.r_dbfs, s_peak_hold_r);

  M5.Display.fillRect(0, 144, 320, 24, TFT_BLACK);
  M5.Display.setTextSize(1);
  M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  M5.Display.setCursor(8, 150);
  const int16_t pk = (m.peak_l > m.peak_r) ? m.peak_l : m.peak_r;
  M5.Display.printf("Peak:%5d  PGA:%s  ", (int)pk, MIC_GAIN_PRESETS[gain_idx].label);

  if (m.clip_recent) {
    M5.Display.setTextColor(TFT_WHITE, TFT_RED);
    M5.Display.printf(" CLIP! (%lu) ", (unsigned long)m.clip_events);
  } else if (m.clip_events > 0) {
    M5.Display.setTextColor(TFT_YELLOW, TFT_BLACK);
    M5.Display.printf("Clips: %lu", (unsigned long)m.clip_events);
  } else {
    M5.Display.setTextColor(TFT_GREEN, TFT_BLACK);
    M5.Display.print("Clips: 0 (OK)");
  }
  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
}

void ui_show_toast(const char* msg, uint16_t color)
{
  M5.Display.fillRect(0, 144, 320, 24, TFT_BLACK);
  M5.Display.setTextSize(1);
  M5.Display.setTextColor(color, TFT_BLACK);
  M5.Display.setCursor(8, 150);
  M5.Display.print(msg);
  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
}
