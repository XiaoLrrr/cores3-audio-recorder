# cores3-audio-recorder — M5Stack CoreS3 双麦 SD 卡 WAV 录音固件

面向 **[M5Stack CoreS3](https://docs.m5stack.com/en/core/CoreS3)** 的高保真双麦录音固件，将板载 **ES7210 双 MEMS 麦克风**采集的 **48 kHz / 16-bit 立体声 PCM** 无损流式保存为标准 `.wav` 文件至 microSD 卡，适合作为扬声器声学测试（爆音、削波、分贝一致性检验）的外置收音设备。

---

## 一、硬件与架构特性

- **双麦立体声原始采样**：直驱 ES7210 (`I2C 0x40`) + `I2S_NUM_1`（`MCK=0, BCK=34, WS=33, DIN=14`），`L = MIC1`、`R = MIC2`，48 kHz / 16-bit 标准 PCM，无软件数字放大失真。
- **1 MB PSRAM 零丢帧缓冲**：`Core 0` 高优先级任务持续读 I2S 写入 1 MB PSRAM 环形缓冲（约 5.4 秒余量）；`Core 1` 主循环按 16 KB 块写 SD 卡并驱动 LCD/触控，彻底避免 SD 卡写盘抖动丢帧与 SPI 总线冲突（CoreS3 的 microSD 与 LCD 共用 `SPI2: SCK=36, MISO=35, MOSI=37, CS=4`）。
- **防掉电 WAV 头同步**：录音期间每 3 秒回写一次 RIFF/data 字节数并 `flush()`，停止时排空缓冲并写入精确文件头。
- **实时电平与削顶监测**：待机与录音均以 ~15 Hz 刷新双声道 dBFS 电平条、峰值保持线、瞬时 Peak 及红色 `CLIP!` 告警计数。
- **硬件模拟增益可调**：支持在 `+18 / +24 / +30 / +33 dB` 四档 ES7210 模拟 PGA 间一键切换，方便近场大音量收音时留足余量防 ADC 削顶。

---

## 二、触屏与串口操作

### 触屏按钮（320×240 横屏）
| 按钮 | 功能 |
|---|---|
| **`REC` / `STOP`** | 开始 / 停止录音（自动生成 `/rec/REC_0001.wav` 递增文件，绝不覆盖） |
| **`GAIN`** | 循环切换 ES7210 硬件模拟 PGA 增益：`+18dB` → `+24dB` → `+30dB` → `+33dB`（默认 `+24dB`） |
| **`REMOUNT SD`** | 待机时重新挂载 microSD 卡并刷新剩余容量与文件数 |

### USB 串口指令（`115200`）
| 指令 | 功能 |
|---|---|
| `R` / `S` | 开始录音 / 停止录音 |
| `G` | 切换 ES7210 模拟增益 |
| `M` | 重挂 SD 卡 |
| `D` | 打印当前录音、电平、削顶、丢帧与电量状态 |
| `@NAME=<标签>` | 指定下一次录音文件名（如 `@NAME=OEM_01` → `/rec/OEM_01.wav`，重名自动追加序号） |
| `@PING` | 返回固件版本、采样率与设备状态 |
| `@LS` | 列出 SD 卡 `/rec` 下所有 WAV 文件及字节数（待机可用） |
| `@READ=<文件名>,<偏移>,<长度>` | 分块（≤1536 B）Base64 + CRC32 校验无损读取录音文件（推荐，抗 USB-CDC 丢包） |
| `@GET=<文件名>` | 流式 Base64 + CRC32 导出指定录音文件（待机可用） |
| `@RM=<文件名>` | 删除 SD 卡 `/rec` 下指定录音文件（待机可用） |

---

## 三、编译与烧录

可在 `platformio.ini` 的 `build_flags` 中覆写 `REC_SAMPLE_RATE`、`REC_DEFAULT_GAIN_IDX`、`REC_RING_KB`、`SD_SPI_FREQ` 等参数。

```bash
# 编译
pio run

# 烧录到 M5Stack CoreS3
pio run -t upload

# 查看串口日志
pio device monitor -b 115200
```

---

## 四、工程结构

```text
cores3-audio-recorder/
├─ platformio.ini          # PlatformIO CoreS3 (16MB Flash / QSPI PSRAM) 配置
└─ src/
   ├─ config.h             # CoreS3 ES7210/I2S/SD 引脚与录音参数宏
   ├─ audio_rec.h / .cpp   # ES7210 驱动、I2S_NUM_1 RX、PSRAM 环形缓冲与实时电平/削顶统计
   ├─ sd_wav.h / .cpp      # microSD 流式 WAV 写入、自动编号与防掉电文件头同步
   ├─ ui_touch.h / .cpp    # 320x240 实时双声道 VU 表、触屏按钮与串口指令解析
   └─ main.cpp             # Core 1 主循环与录音状态机
```
