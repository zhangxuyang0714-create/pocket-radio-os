# Stage 3 完成报告 — 录音机功能验收 (`STAGE3_COMPLETION_REPORT.md`)

- **项目**：Pocket Radio OS（M5Stack Cardputer-ADV，ESP32-S3FN8，无 PSRAM，8MB Flash）
- **阶段三检查点 Commit**：`784f934` (`784f934ad32c5067c0c277dc02b0c5316dbc0602`)
- **审计整改后代码 Commit**：`6fa4da2` (`6fa4da2d09e258d9115cfedc69b9dfdf5df95eef`)
- **当前状态**：`STAGE 3 AUDITED — WAITING FOR INDEPENDENT REVIEW`
- **构建环境**：ESP-IDF `v5.5.3`（云端环境无实体 Cardputer-ADV，所有实体硬件项均标注「待真机验证」）

## 1. Stage 3 目标与交付清单

| 需求项 | 实现位置 | 完成状态 | 验证方式 |
| :--- | :--- | :--- | :--- |
| AudioEngine 单一所有者扩展 I2S RX + ES8311 麦克风采集（无 MCLK、BCLK 作为时钟源、+35ms `SYSTEM(0x0D)=0x01` 武装序列） | `main/audio/audio_engine.h`, `main/audio/audio_engine.cpp` | 已完成 | 编译通过 + 静态核查；实机拾音 **待真机验证** |
| 有界环形缓冲（`8192` 采样 / `16 KiB`，录音启动按需分配、停止立即释放）+ 独立落盘任务 `rec_writer_task` 流式写入 `/sd/pocketradio/recordings/REC_XXXXXX.tmp -> .wav` | `main/audio/wav_recorder.h`, `main/audio/wav_recorder.cpp`, `main/audio/audio_engine.cpp` | 已完成 | 宿主单测 + 编译通过；实机 SD 连续写入 **待真机验证** |
| 剩余空间 `<10 MiB` 保护（启动前检查 + 录音中每 5 秒同步头并复检） | `main/audio/wav_recorder.h`, `main/audio/audio_engine.cpp` | 已完成 | 静态核查 + 编译通过；低空间边界 **待真机验证** |
| 开机 `.tmp` 断电恢复（采样对齐复制到 `.rec`、校验 WAV 头与字节数、重命名为无冲突 `.wav` 后再删除 `.tmp`） | `main/audio/wav_recorder.cpp`, `main/app_main.cpp` | 已完成 | 宿主单测覆盖 4 类边界；实机断电复现 **待真机验证** |
| 非循环录音文件回放（复用 `WavSource` 新增 `loop=false` 支持） | `main/ambient/wav_source.h`, `main/ambient/wav_source.cpp`, `main/audio/audio_engine.cpp` | 已完成 | 宿主单测 + 编译通过；实机外放回放 **待真机验证** |
| 替换录音占位页为正式录音机 UI（主录音页 40 柱波形/电平、暂停/恢复、录音列表、回放页、二次确认删除） | `main/ui/screens_recorder.cpp`, `main/ui/screens_placeholders.cpp`, `main/ui/ui_manager.cpp`, `main/ui/screens_home.cpp` | 已完成 | 编译通过 + 静态核查；实机交互 **待真机验证** |
| 全中文 i18n 与中文字库零缺字构建 | `assets/i18n/zh_CN.json`, `main/ui/i18n_zh.h`, `main/ui/font/zh_font_data.c` | 已完成 | `gen_i18n.py` + `gen.sh` 验证 `Validation: PASS`（0 缺字） |
| 串口真机验收命令扩展（`pr_rec_start` / `pr_rec_pause` / `pr_rec_stop` / `pr_rec_ls` / `pr_rec_play` / `pr_rec_status` 及 `pr_codec_regs` ADC 寄存器） | `main/app_main.cpp` | 已完成 | 编译通过；串口联调 **待真机验证** |
| Stage 3 宿主单元测试（WAV 头构建/解析、SPSC 环缓溢出、流式写入回填、空录音中止、断电 `.tmp` 恢复、文件名安全校验、非循环回放 EOF） | `tests/test_stage3_host.cpp` | 已完成 | `g++ -std=c++17 -Wall -Wextra -Werror` 全量通过 |

## 2. 硬件铁律遵守情况

1. **单一音频所有者**：I2S0 通道（TX 与 RX 半双工互斥切换）与 ES8311（`0x18`）仅由 `AudioEngine` 独占管理，任何时刻不会并发持有 TX/RX 通道，停止录音或播放后均执行 `board::codec_off()`。
2. **共享 I2C 互斥锁**：ES8311 DAC/ADC 配置及 `pr_codec_regs` 读取全部由 `board::i2c_lock()` / `board::i2c_unlock()` 保护，不新建第二套 `i2c_master` 驱动。
3. **无全屏帧缓冲**：录音波形与计时通过 `ui::strip()`（`240×24`）局部刷新，且在 `state::get().screen_on == false` 时完全跳过绘制。
4. **SD 卡安全边界**：沿用 `format_if_mount_failed = false`，录音文件名校验拒绝 `..`、`/`、`\`、`:`，且在审计修复中确保 SD 卸载/重检/格式化前先等待 `AudioEngine` 停止并完成文件关闭。
5. **未越界开发**：严格限定在 Stage 3 与 Stage 1–3 联合审计范围内，未改动分区表，未提前实现 Stage 4–6（网络电台/声音合成等）。
