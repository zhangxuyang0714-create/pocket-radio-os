# Stage 3 编译、自动化测试与待真机验证报告 (`STAGE3_TEST_REPORT.md`)

- **目标代码 Commit**：`6fa4da2` (`6fa4da2d09e258d9115cfedc69b9dfdf5df95eef`)
- **测试日期**：2026-12-09
- **重要声明**：云端环境未连接实体 M5Stack Cardputer-ADV，所有实体硬件行为严格标记为「待真机验证」，绝不伪造任何实机测试结果。

## 1. 测试结果总览（严格分类）

| 类别 | 项数 | 通过 | 失败 | 未执行 / 待真机验证 |
| :--- | :---: | :---: | :---: | :---: |
| 1. 静态检查（字库覆盖、凭据扫描、架构核查） | 4 | 4 | 0 | 0 |
| 2. 自动化宿主单元测试（Stage 2 + Stage 3 + 审计回归） | 3 套件（含 18+ 断言组） | 3 套件全通过 | 0 | 0 |
| 3. 固件编译与产物检查（`idf.py build size`） | 2（检查点 `784f934` + 整改后 `6fa4da2`） | 2 | 0 | 0 |
| 4. 用户此前确认的实体设备反馈（Stage 2 基线） | 5 项反馈 | 3 项正常 + 2 项已定位整改 | 0 | 2 项整改待复测 |
| 5. 尚未执行的实体设备验证（Stage 3 + 审计整改） | 12 项实机用例 | 0 | 0 | **12（待真机验证）** |

## 2. 已通过的静态检查
1. **中文字库覆盖检查**：`python3 tools/i18n/gen_i18n.py`（323 keys）+ `./tools/fontgen/gen.sh` -> `Validation: PASS (0 missing glyphs in i18n or sd_payload across S12/S16/S20)`。
2. **敏感凭据扫描**：全仓库检索 `password/passwd/secret/api_key/token/ssid`，确认无明文 Wi-Fi 密码、API Key 或敏感凭据泄露。
3. **硬件铁律核查**：确认单一 `AudioEngine` I2S/ES8311 所有权、shared I2C 锁、无 MCLK BCLK-first 初始化、Cardputer-ADV TCA8418 唯一键位表、`format_if_mount_failed=false`、分区表零改动。
4. **Git Diff 与工作区干净度检查**：`6fa4da2` 编译产物 `esp_app_desc` 版本为干净 `6fa4da2`（无 `-dirty`）。

## 3. 已通过的自动化宿主单元测试（`g++ -std=c++17 -Wall -Wextra -Werror -O2`）
1. **`tests/test_stage2_host.cpp`** — **PASS**
   - WAV 解析/循环/格式拒绝边界；白/粉/棕噪声生成器统计边界（无 NaN/溢位）。
2. **`tests/test_stage3_host.cpp`** — **PASS**
   - 44B WAV 头构建与解析；`PcmRingBuffer` 读写/回绕/溢出计数；`WavRecorderWriter` 流式写入、周期 `sync_header()`、`finalize()` 原子重命名、空录音 `abort()` 清理；开机 `.tmp` 断电恢复（`scanned=4 recovered=2 skipped=2 failed=0`）；安全文件名校验；非循环 `WavSource` EOF 终止。
3. **`tests/test_audit_regressions_host.cpp`** — **PASS（6/6 用例）**
   - `test_ambient_continuous_and_rapid_switching`：连续切歌与快速连切状态一致性。
   - `test_ambient_list_cancel_and_reenter`：列表浏览按返回不篡改播放页；异步切换期间退出重入不回退旧曲目。
   - `test_ambient_failure_and_pause_resume`：打开失败显示真实错误且 `active_ambient_id=0`；暂停/恢复状态一致。
   - `test_ambient_non_interference_with_stage3_recorder`：Stage 3 录音采集与录音回放不干扰环境音状态裁决。
   - `test_battery_classification_and_usb_separation`：有效电压估算、失败/超界返回未知（非 `0%`）、USB 连接与充电状态严格分离。
   - `test_battery_screen_refresh_never_wakes_screen`：熄屏（`screen_on=false`）及帮助页覆盖时严格禁止触发刷新。

## 4. 已通过的编译检查（ESP-IDF v5.5.3）
- 检查点 `784f934`：`idf.py build size` 成功，`pocket-radio-os.bin` = `1,627,488 B`（`74%` app 分区剩余）。
- 审计整改后 `6fa4da2`：`idf.py build size` 与 `idf.py size-components` 零警告通过，`pocket-radio-os.bin` = `1,632,944 B`（`74%` app 分区剩余）。

## 5. 用户此前确认的实机结果（来自用户真机反馈，非云端测试）
- 中文 UI 显示正常。
- Wi-Fi 连接正常。
- 环境音可实际出声播放。
- 发现问题 001（选第 2 个环境音播放页有时仍显示第 1 个）与需求 002（缺少独立电池详情页）— 均已在 `6fa4da2` 完成修复与实现，待真机复测。

## 6. 尚未执行的实体设备验证清单（全部标记「待真机验证」）
1. `[待真机验证]` 环境音连续切歌（1→2→3→7）、快速连按左右键、列表选第 2 首按 `OK` 与按 `Space`、列表滚动后按 `Back` 取消、退出重入页面状态一致性。
2. `[待真机验证]` 环境音拔卡/缺失文件触发真实错误提示，且不残留“播放中”状态。
3. `[待真机验证]` 系统设置 → 「电池与电源」页面：大字体百分比、图形、电压 mV、充电状态显示「未知(硬件不支持)」、拔插 USB 数据线观察 USB 状态独立变化。
4. `[待真机验证]` 电池页面亮屏 1.5s 局部刷新无闪烁；等待自动熄屏后观察不会自行亮屏。
5. `[待真机验证]` 录音机启动/暂停/恢复/停止保存（验证 `REC_XXXXXX.wav` 生成与实时 40 柱波形）。
6. `[待真机验证]` 录音列表回放（外放声音清晰无爆音、自然播放完毕停止）与二次确认删除。
7. `[待真机验证]` 环境音播放 ↔ 录音采集 ↔ 录音回放交叉切换（验证 I2S TX/RX 半双工切换无死锁、停止后底噪静音）。
8. `[待真机验证]` 串口验收命令：`pr_status`、`pr_audio_status`、`pr_codec_regs`、`pr_rec_start`/`pr_rec_pause`/`pr_rec_stop`/`pr_rec_ls`/`pr_rec_play`/`pr_rec_status`。
9. `[待真机验证]` 录音中直接断电重启，验证开机 `.tmp` 自动恢复为可播放 `.wav` 且列表可见。
10. `[待真机验证]` 剩余空间 `<10 MiB` 保护（可用小容量测试卡或填充文件验证停止并保存已有片段）。
11. `[待真机验证]` 录音期间自动熄屏后持续录音，按键/拿起亮屏正常恢复显示。
12. `[待真机验证]` 实机运行时 `heap_free`、`heap_largest`、`heap_min` 与 `stack_hwm` 指标采集。
