#pragma once
#include <stddef.h>
#include <stdint.h>
#include "config.h"

// ============================================================================
//  CoreS3 microSD WAV 流式存储管理 (与 LCD 共用默认 SPI, 仅在 Core 1 调用)
// ============================================================================

struct SdInfo {
  bool     ready     = false;
  uint32_t total_mb  = 0;
  uint32_t free_mb   = 0;
  uint32_t rec_count = 0;
};

// 初始化或重新挂载 SD 卡
bool   sd_wav_init();
bool   sd_wav_ready();
SdInfo sd_wav_info();

// 串口 @NAME=<label> 设置下一次录音文件名 (不含扩展名, 留空则自动 REC_0001.wav)
void sd_wav_set_next_name(const char* name);

// 打开新 WAV 文件并写入 44 字节占位头
bool sd_wav_open_new(char* out_path, size_t out_path_sz);

// 追加写入 PCM 数据块
size_t sd_wav_write(const uint8_t* data, size_t len);

// 阶段性刷新 WAV 头尺寸与文件缓冲 (防掉电损坏录音)
void sd_wav_sync_header();

// 回填最终 RIFF/data 字节数并关闭 WAV 文件
bool sd_wav_close();

bool        sd_wav_is_open();
uint32_t    sd_wav_data_bytes();
const char* sd_wav_current_path();

// 串口免拔卡文件管理 (仅待机时在 Core 1 调用)
void sd_wav_list_serial();
bool sd_wav_dump_serial(const char* name_or_path);
bool sd_wav_read_chunk_serial(const char* args);
bool sd_wav_remove(const char* name_or_path);
