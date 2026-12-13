# Pocket Radio OS — Stage 5 声音合成器开发与验证报告（STAGE5_SYNTH_REPORT）

- 对应阶段：Stage 5（声音合成器）
- 最高验证等级：`BUILD_PASS` / `HOST_TEST_PASS` / `EMULATOR_PASS`（实体机 ES8311 外放听感为 `HARDWARE_PENDING`）

## 1. DSP 架构与无 PSRAM 优化（`main/synth/`）

### 1.1 定点 Q15 3 轨实时混音引擎（`synth_engine.h/.cpp`）
- **统一工作参数**：固定 `16,000 Hz` 单声道、每块 `256` 采样点（`16 ms/block`），全部混音路径采用定点 Q15 整型运算，无浮点热点、无动态堆分配。
- **3 轨音源架构**：
  1. 轨 0：循环 WAV 环境基底（`WavSource`）或自动回退粉红噪声（当 SD 对应 WAV 缺失时无缝降级，避免静音或崩溃）；
  2. 轨 1：可配置合成噪声发生器（白噪声 / 粉红噪声 / 棕噪声，复用 `NoiseGenerator`）；
  3. 轨 2：低频三角波调制风声（`WindMod`，基于相位累加器与 Q15 包络调制，模拟自然风声起伏）。
- **无爆音增益平滑（Click-Free Gain Slew）**：每次参数调整仅更新目标增益 `target_gain_q15`，在采样循环内逐点逼近 `cur_gain_q15`，消除阶跃跳变导致的咔嗒声（click/pop）。
- **双曲软限幅器（Hyperbolic Soft Limiter）**：`soft_limit()` 对 3 轨叠加后的 32-bit 累加值实施平滑压缩，防止 16-bit PCM 硬削波溢出。

### 1.2 预设管理与原子保存（`preset_store.h/.cpp`）
- **内置预设**：预设 `1`（雨夜书房）与预设 `2`（深林微风）只读保护，**禁止覆盖**。
- **自定义预设保存**：新建自定义预设自动分配 `ID >= 3`，写入 `/sd/pocketradio/synth/presets.json` 时严格执行 `.tmp -> fsync -> .bak -> rename` 原子替换流程。

### 1.3 UI 与串口命令
- **UI（`main/ui/screens_synth.cpp`）**：正式替换并移除 `main/ui/screens_placeholders.cpp`。提供预设切换、3 轨独立实时滑块调参（`Left/Right` 步进调整、`Up/Down` 切轨、`OK/Space` 启停、快捷键保存自定义预设）。
- **串口 CLI（`main/app_main.cpp`）**：新增 `pr_synth_list`、`pr_synth_start <preset_id>`、`pr_synth_gain <track 0..2> <0..100>`、`pr_synth_save <name>`、`pr_synth_status`。

## 2. 云端声学与功能验证结果（`HOST_TEST_PASS` / `EMULATOR_PASS`）

通过 `sim/run_cloud_suite.py` 调用真实 `SynthEngine` 与 `PresetStore` 生成 WAV 并进行声学指标检测：

| 测试项 / 输出音频 | 采样率 | 时长 | 峰值 (int16) | RMS (dBFS) | 连续硬削波 (`hard_clip_runs`) | 状态 |
|---|---|---|---|---|---|---|
| `sim/evidence/audio/synth_preset1.wav`（预设 1） | 16000 Hz | 3.000 s | `9444` | `-21.51 dBFS` | `0` | `EMULATOR_PASS` |
| `sim/evidence/audio/synth_preset2.wav`（预设 2） | 16000 Hz | 3.000 s | `6945` | `-25.03 dBFS` | `0` | `EMULATOR_PASS` |
| `sim/evidence/audio/synth_gain_ramp.wav`（0%→100% 全满载爬坡 + 限幅） | 16000 Hz | 2.000 s | `26604` | `-14.33 dBFS` | `0` | `EMULATOR_PASS` |
| 预设原子保存与默认预设保护 | — | — | 保存自定义预设 `ID=3` 后重载一致；默认 `ID 1/2` 不可覆盖 | — | — | `HOST_TEST_PASS` |

## 3. 硬件待验证项（`HARDWARE_PENDING`）
- 实体 Cardputer-ADV 外放 3 轨满载运行时的 ES8311 DAC 失真度与功放热稳定性；
- 实体按键连续快速微调滑块时的 LCD 局部刷新帧率与音频无缝连续性；
- 实体 SD 卡同时读取轨 0 WAV 文件与保存自定义预设时的 SDSPI 并发延迟。
