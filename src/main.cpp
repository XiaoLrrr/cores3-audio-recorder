/*
 * ============================================================================
 *  M5Stack CoreS3 双麦 SD 卡 WAV 录音机 (cores3-audio-recorder)
 * ============================================================================
 *  - 音频采集: ES7210 双 MEMS 麦 (MIC1=L, MIC2=R), 48 kHz / 16-bit Stereo WAV
 *  - 零丢帧架构: Core 0 专注 I2S RX 写入 1 MB PSRAM 环形缓冲;
 *                Core 1 专注 16 KB 块写 SD 卡 + 320x240 实时电平表与触摸交互
 *  - 触屏按钮: REC/STOP | GAIN (+18/+24/+30/+33 dB) | REMOUNT SD
 *  - 串口控制 (115200): R=开始录音, S=停止录音, G=切增益, M=重挂SD, D=状态, @NAME=<文件名>
 * ============================================================================
 */

#include <Arduino.h>
#include <M5Unified.h>
#include <esp_timer.h>
#include "audio_rec.h"
#include "config.h"
#include "sd_wav.h"
#include "ui_touch.h"

static bool     s_audio_ok   = false;
static SdInfo   s_sd_info;
static uint8_t  s_sd_buf[SD_WRITE_CHUNK];

static uint64_t s_rec_t0_ms  = 0;
static uint64_t s_last_meter = 0;
static uint64_t s_last_stat  = 0;
static uint64_t s_last_sync  = 0;
static int16_t  s_rec_max_pk = 0;

static uint64_t now_ms()
{
  return (uint64_t)(esp_timer_get_time() / 1000ULL);
}

static void start_recording()
{
  if (!s_audio_ok) {
    ui_show_toast("ERROR: ES7210 / I2S init failed", TFT_RED);
    Serial.println("ERR,audio_not_ready");
    return;
  }
  if (!sd_wav_ready()) {
    if (sd_wav_init()) {
      s_sd_info = sd_wav_info();
    } else {
      ui_show_toast("NO SD CARD! Insert TF card first", TFT_YELLOW);
      Serial.println("ERR,no_sd");
      return;
    }
  }

  char path[64];
  if (!sd_wav_open_new(path, sizeof(path))) {
    ui_show_toast("SD OPEN FILE FAILED!", TFT_RED);
    Serial.println("ERR,open_wav_failed");
    return;
  }

  s_rec_max_pk = 0;
  s_rec_t0_ms  = now_ms();
  s_last_sync  = s_rec_t0_ms;
  audio_rec_start_capture();

  Serial.printf("REC,START,file=%s,sr=%lu,ch=%u,bits=%u,pga=%s\n",
                path, (unsigned long)REC_SR, (unsigned)REC_CHANNELS,
                (unsigned)REC_BITS, MIC_GAIN_PRESETS[audio_rec_gain_idx()].label);

  ui_draw_buttons(true, audio_rec_gain_idx(), s_sd_info.ready);
  ui_draw_status(true, 0, path, 0, 0, s_sd_info);
}

static void stop_recording()
{
  if (!audio_rec_is_capturing() && !sd_wav_is_open()) return;

  audio_rec_stop_capture();

  // 把环形缓冲中剩余音频全部写完再关文件, 保证结尾不截断
  size_t n = 0;
  while ((n = audio_rec_read(s_sd_buf, sizeof(s_sd_buf))) > 0) {
    sd_wav_write(s_sd_buf, n);
  }

  const uint32_t bytes   = sd_wav_data_bytes();
  const uint32_t drops   = audio_rec_dropped_bytes();
  const AudioMeter m     = audio_rec_meter();
  const float    dur_s   = (float)bytes / (float)(REC_SR * REC_CHANNELS * (REC_BITS / 8U));
  char           saved[64];
  snprintf(saved, sizeof(saved), "%s", sd_wav_current_path());

  sd_wav_close();
  s_sd_info = sd_wav_info();

  Serial.printf("REC,DONE,file=%s,dur_s=%.2f,bytes=%lu,max_peak=%d,clips=%lu,drops=%lu\n",
                saved, dur_s, (unsigned long)bytes, (int)s_rec_max_pk,
                (unsigned long)m.clip_events, (unsigned long)drops);

  ui_draw_buttons(false, audio_rec_gain_idx(), s_sd_info.ready);
  ui_draw_status(false, 0, saved, bytes, drops, s_sd_info);
}

static void drain_ring_to_sd()
{
  // 每次至少攒够 16 KB (约 85 ms) 再写 SD, 提高 FAT 吞吐效率并减少 SPI 占用
  while (audio_rec_available() >= SD_WRITE_CHUNK) {
    const size_t n = audio_rec_read(s_sd_buf, SD_WRITE_CHUNK);
    if (n == 0) break;
    const size_t w = sd_wav_write(s_sd_buf, n);
    if (w != n) {
      Serial.println("ERR,sd_write_short");
      stop_recording();
      ui_show_toast("SD WRITE ERROR! Stopped", TFT_RED);
      break;
    }
  }
}

void setup()
{
  Serial.begin(115200);
  delay(300);

  auto cfg = M5.config();
  cfg.internal_mic = false; // 由 audio_rec 直接接管 ES7210 + I2S_NUM_1, 零数字削顶
  cfg.internal_spk = false;
  M5.begin(cfg);

  ui_init();
  s_audio_ok = audio_rec_begin();
  sd_wav_init();
  s_sd_info = sd_wav_info();

  Serial.printf("BOOT,cores3-rec,fw=%s,audio=%d,sd=%d,free_mb=%lu,ring_kb=%u,sr=%lu,ch=%u,pga=%s,psram=%u\n",
                FW_VERSION, (int)s_audio_ok, (int)s_sd_info.ready,
                (unsigned long)s_sd_info.free_mb,
                (unsigned)(audio_rec_ring_capacity() / 1024U),
                (unsigned long)REC_SR, (unsigned)REC_CHANNELS,
                MIC_GAIN_PRESETS[audio_rec_gain_idx()].label,
                (unsigned)ESP.getPsramSize());
  Serial.println("KEYS: R=rec  S=stop  G=gain  M=remount_sd  D=status  @NAME=<label>");

  ui_draw_layout(s_audio_ok, s_sd_info, false, audio_rec_gain_idx());
  ui_draw_status(false, 0, nullptr, 0, 0, s_sd_info);
  if (!s_audio_ok) {
    ui_show_toast("ERROR: ES7210 / I2S INIT FAIL!", TFT_RED);
  }
}

void loop()
{
  const bool recording = audio_rec_is_capturing();

  // 1) 录音时优先将 PSRAM 环形缓冲写入 SD 卡
  if (recording) {
    drain_ring_to_sd();
  }

  // 2) 处理触屏与串口交互
  const UiAction act = ui_poll();
  switch (act) {
    case ACT_TOGGLE_REC:
      if (recording) stop_recording();
      else           start_recording();
      break;
    case ACT_START_REC:
      if (!recording) start_recording();
      break;
    case ACT_STOP_REC:
      if (recording) stop_recording();
      break;
    case ACT_CYCLE_GAIN: {
      const int next = (audio_rec_gain_idx() + 1) % N_MIC_GAINS;
      if (audio_rec_set_gain(next)) {
        Serial.printf("GAIN,%s,reg=0x%02X\n",
                      MIC_GAIN_PRESETS[next].label,
                      (unsigned)MIC_GAIN_PRESETS[next].reg_val);
        ui_draw_buttons(audio_rec_is_capturing(), next, s_sd_info.ready);
      }
      break;
    }
    case ACT_REMOUNT_SD:
      if (!audio_rec_is_capturing()) {
        sd_wav_init();
        s_sd_info = sd_wav_info();
        Serial.printf("SD,ready=%d,free_mb=%lu,files=%lu\n",
                      (int)s_sd_info.ready, (unsigned long)s_sd_info.free_mb,
                      (unsigned long)s_sd_info.rec_count);
        ui_draw_buttons(false, audio_rec_gain_idx(), s_sd_info.ready);
        ui_draw_status(false, 0, sd_wav_current_path(), sd_wav_data_bytes(),
                       audio_rec_dropped_bytes(), s_sd_info);
      }
      break;
    case ACT_STATUS: {
      const AudioMeter m = audio_rec_meter();
      Serial.printf("STATUS,rec=%d,sd=%d,free_mb=%lu,pga=%s,l=%.1f,r=%.1f,clips=%lu,drops=%lu,vbat=%ld,psram=%u,ring_kb=%u\n",
                    (int)audio_rec_is_capturing(), (int)s_sd_info.ready,
                    (unsigned long)s_sd_info.free_mb,
                    MIC_GAIN_PRESETS[audio_rec_gain_idx()].label,
                    m.l_dbfs, m.r_dbfs, (unsigned long)m.clip_events,
                    (unsigned long)audio_rec_dropped_bytes(),
                    (long)M5.Power.getBatteryVoltage(),
                    (unsigned)ESP.getPsramSize(),
                    (unsigned)(audio_rec_ring_capacity() / 1024U));
      break;
    }
    default:
      break;
  }

  // 3) 周期刷新电平表 (约 15 Hz) / 状态栏 (录音 5 Hz, 待机 0.5 Hz) / 定时落盘 WAV 头 (每 3 秒)
  const uint64_t t = now_ms();
  const bool rec_now = audio_rec_is_capturing();

  if (s_audio_ok && (t - s_last_meter >= 65ULL)) {
    s_last_meter = t;
    const AudioMeter m = audio_rec_meter();
    if (rec_now) {
      const int16_t pk = (m.peak_l > m.peak_r) ? m.peak_l : m.peak_r;
      if (pk > s_rec_max_pk) s_rec_max_pk = pk;
    }
    ui_draw_meters(m, audio_rec_gain_idx());
  }

  const uint64_t stat_period = rec_now ? 200ULL : 2000ULL;
  if (t - s_last_stat >= stat_period) {
    s_last_stat = t;
    const uint32_t elapsed = rec_now ? (uint32_t)(t - s_rec_t0_ms) : 0U;
    ui_draw_status(rec_now, elapsed, sd_wav_current_path(),
                   sd_wav_data_bytes(), audio_rec_dropped_bytes(), s_sd_info);
  }

  if (rec_now && (t - s_last_sync >= 3000ULL)) {
    s_last_sync = t;
    sd_wav_sync_header();
  }

  delay(5);
}
