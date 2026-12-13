# Pocket Radio OS — 云端虚拟设备环境报告（VIRTUAL_DEVICE_REPORT）

- 生成日期：2026-12-09
- 对应分支：`feat/stage4-6-cloud-dev`（基于基线标签 `stage3-audited-baseline` / `d4780dc`）
- 最高可声明验证等级：`EMULATOR_PASS` / `HOST_TEST_PASS` / `MOCK_TEST_PASS`（**非真机硬件验证 `HARDWARE_PENDING`**）

## 1. 云端仿真方案调研与可行性矩阵

在不修改正式固件所用的 ESP-IDF v5.5.3、不破坏任何硬件驱动、不依赖付费服务的前提下，对主流仿真方案进行了实际环境评估：

| 方案 | 云端可用性 | 外设覆盖（ST7789V2 / TCA8418 / ES8311 / BMI270 / SDSPI / Wi-Fi） | 评估结论 |
|---|---|---|---|
| Espressif QEMU (`qemu-system-xtensa`) | 沙箱未预装 `qemu-system-xtensa` | 不支持 ST7789V2、TCA8418、ES8311、NS4150B、BMI270 及实时 Wi-Fi 音频流 | 仅适合 CPU/UART 基础启动，无法覆盖 LCD 中文渲染、键盘交互与音频链路 |
| Espressif `esp-emulator` | 非官方标准 ESP32-S3 全外设镜像 | 缺少 Cardputer-ADV 定制 I2C/I2S/SPI 外设模型 | 不采用 |
| Wokwi ESP32-S3 Simulation | 无本地 CLI 授权 / 依赖外部云服务 | 无 Cardputer-ADV 整机硬件模型与 ES8311 音频外设 | 不采用 |
| ESP-IDF Linux Host App | 需替换部分 FreeRTOS/驱动组件 | 组件级 mock 仍需独立 UI/音频适配层 | 思想吸收至 Linux Native 仿真器 |
| **Linux Native Virtual Cardputer-ADV (`sim/`)** | **完全可用（g++ C++17 + Python 3）** | **直接复用真实固件核心源码 + 真实中文字库点阵 + 虚拟 240×135 LCD / 键盘 / SD / 音频 / 本地 HTTP 流服务器** | **采用（零侵入固件，隔离在 `sim/` 目录）** |

## 2. Virtual Cardputer-ADV (`sim/`) 架构设计

全部仿真代码隔离在 `sim/` 与 `tests/radio_mock_server.py`，**不包含在 `main/CMakeLists.txt` 的 ESP32-S3 固件构建中**。

### 2.1 复用的真实固件模块
- **网络电台**：`main/radio/station_store.cpp`、`main/radio/icy_mp3_decoder.cpp`、`main/third_party/minimp3/minimp3.h`
- **声音合成器**：`main/synth/preset_store.cpp`、`main/synth/synth_engine.cpp`
- **环境音与噪声源**：`main/ambient/noise_generator.cpp`、`main/ambient/wav_source.cpp`、`main/ambient/ambient_state_logic.h`
- **录音机 WAV 写入与恢复**：`main/audio/wav_recorder.cpp`
- **电池与电源状态逻辑**：`main/board/battery_logic.h`
- **真实中文 UI 文案与字库**：`main/ui/i18n_zh.h`、`main/ui/font/zh_font_data.c`（2-bit 抗锯齿点阵直接光栅化到 240×135 虚拟帧缓冲）

### 2.2 虚拟外设能力
- **240×135 虚拟 LCD Framebuffer**：RGB888 缓冲，直接渲染真实 `zh_font_data.c` 中文点阵并导出 2× 放大 PNG（`sim/evidence/screenshots/01_home.png` ~ `08_help_overlay.png`）。
- **虚拟键盘事件注入**：支持 `Up/Down/Left/Right/OK/Back/Space/H` 及数字键 `0-9`、状态切换脚本化回放。
- **虚拟 SD 卡目录**：临时目录隔离读写，验证电台列表、收藏原子写、合成器自定义预设原子写与断电 `.tmp` 恢复。
- **虚拟音频输出与声学分析**：输出标准 16-bit PCM WAV（`sim/evidence/audio/*.wav`），由 `sim/run_cloud_suite.py` 计算采样率、时长、峰值、RMS dBFS、主频 FFT 及连续削波段数（`hard_clip_runs`）。
- **本地可控 HTTP MP3 测试服务器 (`tests/radio_mock_server.py`)**：支持 `/normal`、`/icy`（`icy-metaint=4096`）、`/drop_once`、`/truncated`、`/corrupt`、`/slow_timeout`、`/bad_type`、`/err404`、`/err500` 共 9 种可控故障场景。

## 3. 云端自动化测试结果汇总

执行命令：
```bash
python3 sim/run_cloud_suite.py
```

- 总结果：**18 PASS / 0 FAIL**（总耗时约 0.02s + 本地服务器与公网实流拉取）
- 原始日志：`sim/evidence/cloud_suite_raw.log`
- 结构化摘要：`sim/evidence/cloud_suite_summary.json`
- 历史 Stage 2/3 与回归宿主单测：`sim/evidence/legacy_host_tests.log`（全部 PASS）

### 3.1 导出的虚拟 LCD 截图清单（8 张，240×135 2× PNG）
1. `sim/evidence/screenshots/01_home.png` — 主界面（5 模块入口 + 状态栏）
2. `sim/evidence/screenshots/02_ambient_playing.png` — 环境音播放界面（权威状态同步）
3. `sim/evidence/screenshots/03_battery_power.png` — 电池与电源独立设置页
4. `sim/evidence/screenshots/04_recorder_active.png` — 录音机界面（电平条与时长）
5. `sim/evidence/screenshots/05_radio_tuner.png` — 网络电台 FM 调谐视图
6. `sim/evidence/screenshots/06_radio_list.png` — 网络电台列表与收藏视图
7. `sim/evidence/screenshots/07_synth_mixer.png` — 声音合成器 3 轨混音界面
8. `sim/evidence/screenshots/08_help_overlay.png` — `H` 键全局帮助浮层

## 4. 边界声明（虚拟环境无法替代硬件的部分）

以下项目在云端虚拟设备中**未验证**，全部标记为 `HARDWARE_PENDING`，须在实体 M5Stack Cardputer-ADV 上验证：
- ESP32-S3 无 PSRAM 条件下 Wi-Fi + mbedTLS + HTTP + minimp3 并发运行的真实动态 Heap 峰值与碎片表现；
- ES8311 无 MCLK 模式下的 I2S RX/TX 动态采样率切换（16 kHz / 44.1 kHz）及 NS4150B 功放外放音质、底噪、POP 音；
- ST7789V2 `offset_rotation=1` 实体屏幕刷屏流畅度与背光休眠唤醒；
- TCA8418 I2C 键盘矩阵、BMI270 陀螺仪唤醒、真实电池 ADC 电压曲线与充电态识别；
- 实体 microSD SDSPI 长期流式录音与拔插异常表现。
