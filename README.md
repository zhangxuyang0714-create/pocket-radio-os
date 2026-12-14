# Pocket Radio OS (`0.6.0-rc2`)

[English](#english) | [中文](#中文)

All-in-one ESP-IDF C++ firmware for **M5Stack Cardputer-ADV** (`ESP32-S3FN8`, **0 PSRAM**, 8 MB Flash), combining **Internet Radio (MP3)**, **Offline Ambient Soundscapes**, **Voice Recorder**, and a **3-Track Real-Time Audio Synthesizer** with a crisp `240×135` Chinese bitmap UI.

为 **M5Stack Cardputer-ADV**（`ESP32-S3FN8`，**无 PSRAM**，8 MB Flash）打造的 ESP-IDF 原生 C++ 全功能音频一体机固件，集成**网络电台（MP3）**、**离线环境音**、**随身录音机**与 **3 轨实时声音合成器**，并配备 `240×135` 抗锯齿中文点阵 UI。

---

## Demo Photos & Screenshots / 演示照片与界面预览

### Real Hardware Photos / 实机运行实拍（M5Stack Cardputer-ADV）

| Home Menu / 首页菜单 | Internet Radio 101.7 / 网络电台与倒计时 | 3-Track Synth / 声音合成混音 |
| :---: | :---: | :---: |
| ![Home Hardware](docs/photos/demo_home_menu.jpg) | ![Radio Hardware](docs/photos/demo_radio_101_7.jpg) | ![Synth Hardware](docs/photos/demo_synth_mixer.jpg) |

### 9-Screen UI Overview / 九宫格完整界面总览

![Pocket Radio OS V2 UI Overview](docs/Pocket_Radio_OS_V2_UI.jpg)

### 56-Key Hardware Keymap / 实体键盘 56 键交互分布图

![Pocket Radio OS 56-Key Hardware Layout](docs/Pocket_Radio_OS_%E9%94%AE%E4%BD%8D%E5%9B%BE.jpg)

### Rendered Firmware Screen Captures / 固件实际字体渲染截图

| Home / 首页 | Radio Tuner / 网络电台 | Radio List / 电台列表 |
| :---: | :---: | :---: |
| ![Home](sim/evidence/screenshots/01_home.png) | ![Radio Tuner](sim/evidence/screenshots/05_radio_tuner.png) | ![Radio List](sim/evidence/screenshots/06_radio_list.png) |

| Ambient Player / 环境声音 | 3-Track Synth / 声音合成 | Voice Recorder / 录音机 |
| :---: | :---: | :---: |
| ![Ambient](sim/evidence/screenshots/02_ambient_playing.png) | ![Synth Mixer](sim/evidence/screenshots/07_synth_mixer.png) | ![Recorder](sim/evidence/screenshots/04_recorder_active.png) |

| Battery & Settings / 电池与设置 | Global Key Help / 快捷键帮助 |
| :---: | :---: |
| ![Battery](sim/evidence/screenshots/03_battery_power.png) | ![Help](sim/evidence/screenshots/08_help_overlay.png) |

> **Hardware Verified (`0.6.0-rc2` / `app_sha=4646add817bf0968`)**: Landscape `rot=0` display, ICY CJK song-title rendering (`陈雪凝 - 绿色`, `0` missing glyphs), live `剩余MM:SS` sleep countdown (`剩余29:55`), `48 KiB`/`32 KiB` streaming buffers, ES8311 audio output, SD storage, and all 9 key-state audit suites are verified on the physical M5Stack Cardputer-ADV shown above.

---

<a id="english"></a>

## English

### 1. Product Overview & Key Features

- **Internet Radio (`MP3` over HTTP/HTTPS)**: `minimp3` fixed-point decode pinned to Core 1 (`Core 0` dedicated to Wi-Fi/lwIP/TLS), ICY `StreamTitle` extraction, paged ring buffer (`48 KiB` HTTP / `32 KiB` HTTPS / `16 KiB` OOM fallback), `esp_crt_bundle_attach` TLS certificate verification, automatic fallback URL & reconnect hysteresis, FM dial UI, and preset slots `1–10`.
- **Offline Ambient Soundscapes**: Reads microSD `*.wav` tracks with seamless `50 ms` crossfaded looping plus 3 built-in algorithmic noise generators (White / Pink / Brown noise — usable even without an SD card).
- **3-Track Real-Time Audio Synthesizer**: `16 kHz` Q15 fixed-point mixer mixing WAV base layers, algorithmic noise, and modulated wind, with click-free gain smoothing, soft limiter (`0` hard clipping), and atomic custom preset saving (`presets.json`).
- **Voice Recorder & Crash Recovery**: `16 kHz / 16-bit / Mono` I2S microphone capture via double-buffered writer task to `.tmp -> .wav`, live waveform bar display, and automatic recovery of interrupted `.tmp` recordings on next boot.
- **Power & Display**: Live `MM:SS` sleep countdown (`15–120 min`) preserved across transient radio rebuffering/reconnecting with configurable fade-out auto-stop, `BMI270` 6-axis pickup-to-wake (tilt, vertical lift impulse, and angular velocity), and USB power / battery ADC telemetry.
- **Anti-Aliased Offline CJK Bitmap Font (`zh_font`)**: `9,745` glyphs in `S12` & `S16` (all GB2312 L1+L2, common Big5 Traditional Chinese, JIS Level-1 Kanji, Hiragana/Katakana, CJK punctuation, music symbols `♪♫`, and lowercase Latin-1 accents) + `504` glyphs in `S20`.

---

### 2. Required Hardware

| Component | Specification / Model | Role in Pocket Radio OS |
| :--- | :--- | :--- |
| **Main Controller** | **M5Stack Cardputer-ADV** (`ESP32-S3FN8`, 240 MHz dual-core, **8 MB Flash, 0 PSRAM**) | Compute, Wi-Fi STA, USB-Serial-JTAG (`115200 bps`) |
| **Display** | Integrated **ST7789V2 `240×135` TFT LCD** (SPI, `rot=0` landscape) | 2bpp CJK UI, FM dial, live countdown & waveform |
| **Audio Codec & Amp** | Integrated **ES8311** (`0x18` I²C) + **NS4150B** amplifier + onboard mic + 3.5 mm jack | Speaker/headphone playback & `16 kHz` mono mic capture |
| **Keyboard & Sensors** | Integrated **TCA8418** (`0x34` I²C, 56-key matrix) + **BMI270** 6-axis IMU + Battery ADC (`G10`) | Physical shortcut navigation, pickup-to-wake, battery reading |
| **microSD Card** | **microSD / SDSC / SDHC** formatted as **FAT16 or FAT32** (verified with 2 GB SDSC FAT16, mounted at `/sd`) | Stores radio list, ambient WAVs, synth presets, settings, and `REC_*.wav` |
| **Data Cable** | **USB-C data cable** + `>= 5V / 1A` USB power | Flashing (`0x10000`), serial monitoring, and USB SD file upload |

---

### 3. Adding Internet Radio Stations (Exact Path & Format)

- **microSD Runtime Path**: **`/sd/pocketradio/radio/stations.json`**
- **Repository Template**: [`sd_payload/pocketradio/radio/stations.json`](sd_payload/pocketradio/radio/stations.json)
- **Complete Spec**: [`sd_payload/pocketradio/AGENTS.md`](sd_payload/pocketradio/AGENTS.md) (§3)

#### Rules & Constraints
1. Maximum **`32` stations**, UTF-8 JSON file size `<= 32 KB`.
2. **Stream Format**: Direct **HTTP or HTTPS MP3** (`audio/mpeg` or `audio/mp3`) only (`minimp3` decoder). HLS `.m3u8`, AAC, OGG, Opus, FLAC, and WMA are **not** supported.
3. **Recommended Bitrate**: `32–128 kbps` (`22050 Hz` or `44100 Hz`) streams smoothly with zero underruns on 0-PSRAM ESP32-S3 (`320 kbps` streams require more network stability).
4. **Field Names** (note `"name"`, not `"name_zh"`):

```json
{
  "version": 1,
  "stations": [
    {
      "id": 14,
      "name": "上海丽都",
      "region": "上海",
      "group": "sh",
      "freq_mhz": 107.2,
      "url": "https://radio.nitro-server.uk/listen/1940sshanghaioldtimesmusicradio/radio.mp3",
      "fallback_url": "",
      "enabled": true,
      "default_slot": 0,
      "note": "Shanghai Vintage 44.1kHz 128kbps"
    }
  ]
}
```

- `freq_mhz`: `60.0`–`120.0` (used to render the FM dial scale).
- `default_slot`: `1`–`10` binds numeric quick-keys (`0` = slot `10`); `0` = list/arrow access only.

#### Push `stations.json` via USB Without Removing the SD Card
```bash
python3 tools/upload_sd_serial.py \
  --port /dev/ttyACM0 \
  --src sd_payload/pocketradio/radio/stations.json \
  --rel radio/stations.json
```
Then run `pr_reboot` on serial (or select **Settings → Reload Content** on the device).

---

### 4. Adding Ambient Sounds (Exact Path & WAV Format)

- **microSD Audio Directory**: **`/sd/pocketradio/ambient/*.wav`**
- **microSD Index File**: **`/sd/pocketradio/ambient/library.json`**
- **Repository Template**: [`sd_payload/pocketradio/ambient/library.json`](sd_payload/pocketradio/ambient/library.json)
- **Complete Spec**: [`sd_payload/pocketradio/AGENTS.md`](sd_payload/pocketradio/AGENTS.md) (§4) & [`docs/AMBIENT_ASSETS.md`](docs/AMBIENT_ASSETS.md)

#### Two Ways to Add Ambient Tracks
1. **Method A — Indexed in `library.json` (Recommended)**: Add an entry under `"sounds"` (max `32` items, `<= 32 KB`; note this file uses **`"name_zh"`**):
   ```json
   {
     "version": 1,
     "sounds": [
       {"id": 1, "name_zh": "夜晚雨声", "file": "01_rain.wav", "icon": "rain", "loop": true, "gain": 0.95},
       {"id": 7, "name_zh": "白噪音",   "generator": "white_noise", "gain": 0.55}
     ]
   }
   ```
   *(Do not alter IDs `1–9` if referenced by `synth/presets.json`.)*
2. **Method B — Drop-In Auto-Discovery**: Copy any compliant `*.wav` directly into `/sd/pocketradio/ambient/`. Unlisted WAVs are automatically appended in alphabetical order (`gain=0.85`, `loop=true`, ignoring `.` / `._` hidden files).

#### Mandatory `.wav` Format & `ffmpeg` Transcode Command
- Standard uncompressed **RIFF/WAVE `pcm_s16le` (16-bit PCM)**, `8000–48000 Hz`, 1 or 2 channels.
- **Recommended spec** (low SD bandwidth & directly reusable by the 3-Track Synth): **`16000 Hz / Mono / 16-bit PCM`**:

```bash
ffmpeg -y -i input_audio.mp3 \
  -af "highpass=f=25,alimiter=limit=-3dB" \
  -ac 1 -ar 16000 -sample_fmt s16 -c:a pcm_s16le \
  07_custom.wav
```

To fetch & transcode the 6 default CC0 ambient tracks locally:
```bash
python3 tools/fetch_ambient_assets.py
```

#### Protected SD Paths (User Data)
- `/sd/pocketradio/synth/presets.json` — 3-track synth presets (up to 16)
- `/sd/pocketradio/config/settings.json` — User device settings (5s debounced atomic save)
- `/sd/pocketradio/radio/favorites.json` — User favorite stations
- `/sd/pocketradio/recordings/REC_*.wav` — User voice recordings (read-only for agents)

---

### 5. Build, Host Tests & Safe Incremental Flash

```bash
# 1. Regenerate i18n strings & 9,745-glyph CJK bitmap fonts (requires NotoSansSC-Regular.otf in tools/fontgen/cache/)
python3 tools/i18n/gen_i18n.py
./tools/fontgen/gen.sh

# 2. Run all 6 host C++ test suites (including ASan + UBSan + LSan concurrency suite)
gcc -O2 -c main/ui/font/zh_font_data.c -o /tmp/zh_font_data.o
g++ -std=c++17 -O2 -Wall -Itools/fontgen/test_host_mock -Imain/ui/font -Imain \
  tools/fontgen/test_font_host.cpp main/ui/font/zh_font.cpp /tmp/zh_font_data.o -o /tmp/test_font_host && /tmp/test_font_host
g++ -std=c++17 -O2 -Wall -Imain tests/test_audit_regressions_host.cpp -o /tmp/test_audit_regressions_host && /tmp/test_audit_regressions_host
g++ -std=c++17 -O2 -Wall -Imain tests/test_key_logic_host.cpp main/input/key_router.cpp -o /tmp/test_key_logic_host && /tmp/test_key_logic_host
g++ -std=c++17 -O2 -Wall -Imain tests/test_stage2_host.cpp main/ambient/noise_generator.cpp main/ambient/wav_source.cpp -lm -o /tmp/test_stage2_host && /tmp/test_stage2_host
g++ -std=c++17 -O2 -Wall -Imain tests/test_stage3_host.cpp main/ambient/wav_source.cpp main/audio/wav_recorder.cpp -lm -o /tmp/test_stage3_host && /tmp/test_stage3_host

# 3. Compile ESP32-S3 firmware (ESP-IDF v5.5.x)
source ~/esp/esp-idf-v5.5.5/export.sh
idf.py build size

# 4. Safe incremental flash (0x10000 app partition ONLY — preserves NVS Wi-Fi credentials & SD card)
esptool.py --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  --before default_reset --after watchdog_reset \
  write_flash --flash_mode dio --flash_size 8MB --flash_freq 80m \
  0x10000 build/pocket-radio-os.bin

# 5. Live hardware verification (all 9 UI & key-routing paths)
python3 tools/audit_keys_hw.py
```

---

<a id="中文"></a>

## 中文

### 1. 产品介绍与核心特性

Pocket Radio OS 是专为 **M5Stack Cardputer-ADV**（`ESP32-S3FN8`，240 MHz 双核，**8 MB Flash / 无 PSRAM**）设计的原生 C++ 便携音频终端固件，兼顾极简盲操键盘体验、离线助眠白噪音与网络流媒体直播：

- **网络电台（HTTP/HTTPS 直连 MP3）**：`minimp3` 定点解码独立绑定 Core 1（Core 0 专跑 Wi-Fi/lwIP/TLS），支持 `esp_crt_bundle_attach` TLS 证书校验、ICY 歌名实时解析、分页环形缓冲（HTTP `48 KiB` / HTTPS `32 KiB`）、自动故障转移与重连抑制，以及调频刻度/列表/收藏/数字快捷键 `1–10`。
- **离线环境声音**：读取 microSD 卡标准 `.wav` 声景并实现 50 ms 无爆音无缝循环，同时内置算法白噪音、粉红噪音、棕噪音（无 SD 卡也能直接使用）。
- **三轨实时声音合成器**：`16 kHz` Q15 定点 3 轨实时混音器，可叠加自然 WAV 底噪、粉/白/棕噪音与调制风声，支持防爆音增益平滑、软限幅防削波与自定义预设原子保存。
- **随身录音机与断电恢复**：ES8311 + I2S 麦克风采集 `16 kHz / 16-bit / 单声道` WAV，双缓冲写入、实时音频波形条，并在异常断电后开机自动修复 `.tmp` 录音头为正常 `.wav`。
- **睡眠定时与拿起亮屏**：支持 `15–120 分钟` 动态倒计时（底部实时刷新 `剩余MM:SS`，网络电台缓冲或重连期间**不会清零重置**，到期渐弱停播），以及基于 BMI270 的熄屏基准倾角 + 抬起冲量 + 陀螺仪角速度三合一拿起亮屏。
- **离线抗锯齿中文字库**：`S12` / `S16` 已覆盖 **`9,745` 个字模**（GB2312 一二级汉字全集 + Big5 常用繁体 + JIS 一级汉字 + 日文假名 + CJK 标点 + 音乐符号 `♪♫` + Latin-1 小写变音字母），`S20` 覆盖 `504` 个常用界面/标题字符。

---

### 2. 所需硬件清单

| 组件 | 规格型号 | 用途说明 |
| :--- | :--- | :--- |
| **主控整机** | **M5Stack Cardputer-ADV**（`ESP32-S3FN8`，240 MHz 双核，**8 MB Flash，无 PSRAM**） | 主控芯片、2.4G Wi-Fi STA、原生 USB-Serial-JTAG（`115200 bps`） |
| **显示屏** | 板载 **ST7789V2 `240×135` TFT LCD**（SPI 横屏 `rot=0`） | 中文点阵界面、FM 刻度盘、实时倒计时与录音波形 |
| **音频与外放** | 板载 **ES8311 编解码芯片**（I²C `0x18`）+ **NS4150B 功放** + 麦克风 + 3.5 mm 耳机口 | 喇叭外放/耳机监听、16 kHz 单声道录音采集 |
| **键盘与传感器** | 板载 **TCA8418**（I²C `0x34` 56 键矩阵）+ **BMI270 六轴 IMU** + 电池 ADC (`G10`) | 56 键全球局快捷操作、拿起亮屏感知、电量监测 |
| **microSD 卡** | **microSD / TF 卡**，格式化为 **FAT16 或 FAT32**（实测 2 GB SDSC FAT16，挂载点 `/sd`） | 存放电台表、环境音 WAV、合成预设、系统配置与用户录音 |
| **连接线材** | **USB-C 数据线** + `>= 5V / 1A` 供电 | 固件增量烧录（`0x10000`）、串口调试、免拔卡上传 SD 配置文件 |

---

### 3. 广播添加路径与配置规范

- **SD 卡实际路径**：**`/sd/pocketradio/radio/stations.json`**
- **仓库默认模板**：[`sd_payload/pocketradio/radio/stations.json`](sd_payload/pocketradio/radio/stations.json)
- **完整开发规范**：[`sd_payload/pocketradio/AGENTS.md`](sd_payload/pocketradio/AGENTS.md) 第 3 节

#### 配置要点
1. 单文件 `<= 32 KB`，最多加载 **`32` 条电台**（UTF-8 JSON）。
2. **流媒体要求**：必须为**直连 HTTP/HTTPS MP3**（`audio/mpeg` / `audio/mp3`）；固件采用 `minimp3` 解码，**不支持** HLS `.m3u8`、AAC、OGG、Opus、FLAC、WMA。
3. **码率建议**：强烈建议 `32–128 kbps`（`22050 Hz` / `44100 Hz`）以保证在 0-PSRAM ESP32-S3 上长时间零欠载稳播；`320 kbps` 高码率在跨国网络波动时更容易触发短暂缓冲。
4. **字段示例**（注意这里电台名字段是 **`"name"`**，频率范围 `60.0–120.0`，`default_slot` `1–10` 对应键盘数字键 `1–9、0`）：

```json
{
  "version": 1,
  "stations": [
    {
      "id": 4,
      "name": "华语流行",
      "region": "中国",
      "group": "sh",
      "freq_mhz": 103.7,
      "url": "https://antares.dribbcast.com/proxy/cpop?mp=/s",
      "fallback_url": "",
      "enabled": true,
      "default_slot": 4,
      "note": "Big B Radio C-Pop HTTPS MP3 44.1kHz 128kbps"
    }
  ]
}
```

#### 免拔卡上传到设备 SD 卡
```bash
python3 tools/upload_sd_serial.py \
  --port /dev/ttyACM0 \
  --src sd_payload/pocketradio/radio/stations.json \
  --rel radio/stations.json
```
上传完成后发送串口 `pr_reboot`（或在设备端进入 **系统设置 → 重新加载内容**）即可生效，无需重刷固件。

---

### 4. 环境音添加路径与转码规范

- **SD 卡音频目录**：**`/sd/pocketradio/ambient/*.wav`**
- **SD 卡索引文件**：**`/sd/pocketradio/ambient/library.json`**
- **仓库默认模板**：[`sd_payload/pocketradio/ambient/library.json`](sd_payload/pocketradio/ambient/library.json)
- **完整规则与 CC0 素材报告**：[`sd_payload/pocketradio/AGENTS.md`](sd_payload/pocketradio/AGENTS.md) 第 4 节、[`docs/AMBIENT_ASSETS.md`](docs/AMBIENT_ASSETS.md)

#### 两种添加方式
1. **方式 A（推荐，编辑 `library.json` 索引）**：在 `/sd/pocketradio/ambient/library.json` 中追加条目（上限 `32` 条 / `<= 32 KB`；注意环境音名称字段为 **`"name_zh"`**，且尽量勿改已有 `1–9` 的 ID 以免影响 `synth/presets.json`）：
   ```json
   {
     "version": 1,
     "sounds": [
       {"id": 1, "name_zh": "夜晚雨声", "file": "01_rain.wav", "icon": "rain", "loop": true, "gain": 0.95},
       {"id": 7, "name_zh": "白噪音",   "generator": "white_noise", "gain": 0.55}
     ]
   }
   ```
2. **方式 B（免改配置，直接拷贝 `.wav` 自动发现）**：只要把合规 `.wav` 文件放入 `/sd/pocketradio/ambient/` 目录，固件开机扫描会自动将未列入 `library.json` 的 WAV 文件按文件名排序追加到列表末尾（默认 `gain=0.85`、`loop=true`）。

#### `.wav` 硬性格式与一键转码命令
- 必须为未压缩标准 **RIFF/WAVE `pcm_s16le`（16-bit PCM）**，采样率 `8000–48000 Hz`，单声道或立体声。
- **强烈推荐格式**（体积最小、SD 读卡最稳、且可被 3 轨合成器直接复用）：**`16000 Hz / 单声道 / 16-bit PCM`**：

```bash
ffmpeg -y -i 原始音频.mp3 \
  -af "highpass=f=25,alimiter=limit=-3dB" \
  -ac 1 -ar 16000 -sample_fmt s16 -c:a pcm_s16le \
  07_custom.wav
```

仓库内已包含 6 段 CC0 环境音自动下载校验脚本：
```bash
python3 tools/fetch_ambient_assets.py
```

---

### 5. 安全与工程审计摘要（GitHub 发布前审查）

- **内存与并发安全**：6 套宿主单元测试（含 `ASan + UBSan + LSan` 并发压测与断流倒计时保留单测）全部通过；`main/` 非第三方源码中未检出 `strcpy`/`strcat`/`sprintf`/`vsprintf`/`gets` 危险函数。
- **网络与凭据隔离**：全量 HTTPS 流均强制启用 `esp_crt_bundle_attach`（未关闭证书校验）；Wi-Fi 凭据仅存于芯片 NVS，不写入 SD 卡或 UI 日志；本地 `flash_backup_*.bin`（含 NVS Wi-Fi 凭据）、`hw_verify_out/`（含本地测试 SSID/IP 日志）与临时补丁包均已在 `.gitignore` 中严格屏蔽，严禁随仓库上传。
- **真机实测基线**：已在实体 M5Stack Cardputer-ADV（`fw_ver=0.6.0-rc2` / `app_sha=4646add817bf0968`）验证通过屏幕方向、ES8311/NS4150B 音频输出、128k 零欠载电台、缓冲期间 15 分钟倒计时连续性、到期渐弱自动停播及全部 9 项按键状态机回归（`tools/audit_keys_hw.py` `9/9 PASS`）。

---

### 6. 更多文档索引 / Further Documentation

- [SD 卡完整维护与智能体规范 (`sd_payload/pocketradio/AGENTS.md`)](sd_payload/pocketradio/AGENTS.md)
- [环境音素材生成与 CC0 授权核查 (`docs/AMBIENT_ASSETS.md`)](docs/AMBIENT_ASSETS.md)
- [系统架构说明 (`docs/ARCHITECTURE.md`)](docs/ARCHITECTURE.md)
- [产品需求与设计规格 (`docs/SPEC_V2.md`)](docs/SPEC_V2.md)
- [中文字库生成报告 (`docs/FONT_REPORT.md`)](docs/FONT_REPORT.md)
- [已知问题与验收边界 (`KNOWN_ISSUES_AND_RISKS.md`)](KNOWN_ISSUES_AND_RISKS.md)

---

### 7. License / 许可证

MIT License — see [LICENSE](LICENSE). Copyright (c) 2026 zhangxuyang0714-create.
