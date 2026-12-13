# Pocket Radio OS — Stage 1–6 全阶段联合终审报告（STAGE1_6_FINAL_AUDIT_REPORT）

- 审计日期：2026-12-09
- 审计基线：分支 `feat/stage4-6-cloud-dev`（基于基线标签 `stage3-audited-baseline` / `d4780dc`）
- 交付状态：`CLOUD DEVELOPMENT COMPLETE — INDEPENDENT REVIEW AND HARDWARE VALIDATION PENDING`

## 1. 验证等级定义（严格防虚标承诺）

本报告每条结论严格采用以下标签，**绝不将云端构建或虚拟仿真等同于实体硬件验收**：
- `SOURCE_REVIEW`：源码与架构静态核查通过
- `BUILD_PASS`：ESP-IDF v5.5.3 ESP32-S3 正式固件编译通过
- `HOST_TEST_PASS`：Linux 宿主 C++ 单元测试编译运行通过
- `EMULATOR_PASS`：Linux Native Virtual Cardputer-ADV 仿真器自动化用例通过
- `MOCK_TEST_PASS`：本地可控 HTTP 流媒体服务器故障矩阵通过
- `HARDWARE_PENDING`：尚未在实体 M5Stack Cardputer-ADV 上执行，待本地 Agent/用户实测

## 2. 硬件铁律与基线保护核查

| 核查项 | 现状与证据 | 验证等级 |
|---|---|---|
| Stage 3 审计基线完整保留 | 已打注释标签 `stage3-audited-baseline` (`d4780dc`)；`stage3_rollback/` 完整保留原 3 个二进制与 SHA-256 | `SOURCE_REVIEW` / `BUILD_PASS` |
| 分区表与 Bootloader 未修改 | `bootloader.bin` (`cdd684f4...`) 与 `partition-table.bin` (`fabcbebf...`) SHA-256 与 Stage 3 完全一致 | `BUILD_PASS` |
| 唯一 I2C 锁与无 MCLK ES8311 | 保留 `AudioEngine` 单一所有者，未在 UI 或网络任务直接操作 I2C/I2S/ES8311 | `SOURCE_REVIEW` / `HARDWARE_PENDING` |
| ST7789V2 `offset_rotation=1` 与 0 缺字字库 | `zh_CN.json` 341 条全量生成，`font_size_report.json` 报告 0 缺字 | `BUILD_PASS` / `EMULATOR_PASS` |
| TLS 安全校验未弱化 | `audio_engine.cpp` 使用 `esp_crt_bundle_attach`，未启用跳过证书校验选项 | `SOURCE_REVIEW` / `BUILD_PASS` |
| 仿真代码与固件严格隔离 | `sim/` 与 `tests/` 不参与 `main/CMakeLists.txt` 编译 | `SOURCE_REVIEW` / `BUILD_PASS` |

## 3. 全阶段模块审计矩阵（Stage 1 – Stage 6）

| 阶段 | 核心模块 | 关键审计点 | 云端验证结果 | 真机状态 |
|---|---|---|---|---|
| Stage 1 | 框架、屏幕、键盘、Wi-Fi、电池设置页（问题 002） | 独立电池电源页、充电/供电区分、刷新不唤醒熄屏 | `BUILD_PASS`, `HOST_TEST_PASS`, `EMULATOR_PASS` | `HARDWARE_PENDING`（基础中文/Wi-Fi 用户此前实测正常） |
| Stage 2 | 环境音播放器（问题 001） | 光标/请求/实际播放三态分离、快速连续切歌不串台、与录音无干扰 | `BUILD_PASS`, `HOST_TEST_PASS`, `EMULATOR_PASS` | `HARDWARE_PENDING` |
| Stage 3 | 录音机与 `.tmp` 断电恢复 | 单一所有者 I2S RX、有界缓冲、`<10MB` 保护、开机恢复 `.tmp -> .wav`、二次确认删除 | `BUILD_PASS`, `HOST_TEST_PASS`, `EMULATOR_PASS` | `HARDWARE_PENDING` |
| Stage 4 | 网络电台（MP3 + ICY + 收藏） | `minimp3` CC0 集成、`16 KiB` 按需环形缓冲、ICY 剥离、3 次重连、6 个实测公网流、9 项故障矩阵 | `BUILD_PASS`, `HOST_TEST_PASS`, `MOCK_TEST_PASS`, `EMULATOR_PASS` | `HARDWARE_PENDING` |
| Stage 5 | 声音合成器（Q15 3 轨混音） | 16 kHz 定点 Q15、无爆音增益平滑、双曲软限幅（0 硬削波）、原子保存预设且保护 ID 1-2 | `BUILD_PASS`, `HOST_TEST_PASS`, `EMULATOR_PASS` | `HARDWARE_PENDING` |
| Stage 6 | 系统集成、压测与交付 | 退役占位页、60 次跨模式切换压测、DIRAM 42.2% (197.5 KiB 剩余)、ZIP 解压重编验证 | `BUILD_PASS`, `HOST_TEST_PASS`, `EMULATOR_PASS` | `HARDWARE_PENDING` |

## 4. 本轮审计发现与闭环缺陷

- **`AUDIT-S4-01`（高危解码缺陷 — 已修复并闭环）**：
  - **发现位置**：`main/radio/icy_mp3_decoder.cpp` `Mp3StreamDecoder::decode_next()`。
  - **问题根因**：初版在 `in_len_ >= 128` 即触发 `mp3dec_decode_frame()`，导致小块流式输入时前瞻字节不足，产生大量假同步跳帧（78 帧仅解出 7 帧，71 次 skip）。
  - **修复措施**：引入 `flush` 参数；非 EOF 保持 `>= 2048 B` 解码前瞻阈值，EOF 时 `flush=true` 降至 `>= 128 B` 排空尾帧。
  - **回归证据**：`sim/run_cloud_suite.py` 重跑后 `/normal` 与 `/icy` 均达到 `78 frames / 0 skips / 2.038 s`；已重编进最终固件 `pocket-radio-os.bin`（`e667b7aa...`）。

## 5. 独立复审指引（面向 GPT-6.2）

建议独立复审重点核查以下文件与产物：
1. `git_diff_from_stage3.patch`（相对 `stage3-audited-baseline` 的完整代码差异）
2. `main/audio/audio_engine.cpp`（单一所有者状态机、按需 `radio_net_task` 生命周期、I2S 动态采样率切换）
3. `main/radio/icy_mp3_decoder.cpp`（`AUDIT-S4-01` 修复与 ICY 元数据剥离边界）
4. `main/synth/synth_engine.cpp`（Q15 溢出防护与软限幅）
5. `sim/evidence/cloud_suite_summary.json`、`sim/evidence/legacy_host_tests.log` 及 8 张截图 / 6 段音频证据
6. `KNOWN_ISSUES_AND_RISKS.md`（已知限制与真机重点风险项）
