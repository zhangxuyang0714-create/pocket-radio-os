# Pocket Radio OS — Stage 3 审计交付与独立复审交接报告（STAGE3_HANDOFF_REPORT）

**项目当前状态**：**`STAGE 3 AUDITED — WAITING FOR INDEPENDENT REVIEW`**  
**交接日期**：2026-12-09  
**交接对象**：用户 & GPT-6.2 独立复审  
**强制约束**：本阶段已完成 Stage 3 录音机开发、Stage 1–3 联合审计、已知问题修复、回归测试与 ZIP 打包；**未启动 Stage 4–6**，等待独立复审与用户明确授权。

---

## 1. Git 提交范围与版本标识

| 节点 | Commit ID | 说明 |
|---|---|---|
| Stage 2 真机验证基线 | `ac46aeb` | ES8311 解静音真机验证通过 |
| 云端接手起始 HEAD | `3646a7f` | 云端交接审计与 README 基线 |
| Stage 3 审计前检查点 | `784f934ad32c5067c0c277dc02b0c5316dbc0602` (`784f934`) | Stage 3 录音机完整实现与宿主单测 |
| Stage 3 审计整改代码提交 | `6fa4da2d09e258d9115cfedc69b9dfdf5df95eef` (`6fa4da2`) | 修复已知问题 001、新增电池详情页（002）、修复全部 P0/P1 及低风险 P2 |
| 审计范围 | `3646a7f..6fa4da2`（代码变更），外加本轮最终报告文档提交 | 完整代码差异已导出为压缩包内 `git_diff_stage3_and_audit.patch` |

> **说明**：固件二进制文件（`firmware_release/pocket-radio-os.bin` 等）严格基于干净无 `-dirty` 的代码提交 `6fa4da2` 编译生成；随后的提交仅包含 Markdown 报告与 `PROGRESS.md`/`README.md` 文档更新，不改变任何固件代码或校验和。

---

## 2. 修改与新增文件清单（`3646a7f..6fa4da2` 代码层，共 33 文件）

- **音频与录音核心**：
  - `main/audio/wav_recorder.h` / `main/audio/wav_recorder.cpp`（新增：44B WAV 头、无锁 SPSC `PcmRingBuffer`、`.tmp` 流式写盘与 5s 周期 `fsync`、`<10 MiB` 空间保护、开机 `.tmp` 断电恢复）
  - `main/audio/audio_engine.h` / `main/audio/audio_engine.cpp`（扩展 I2S RX + ES8311 ADC 采集、录音回放互斥、`requested_ambient_id`/`ambient_req_seq`、同帧多条 `StartAmbient` 合并、`stop_and_wait_idle(3000)` 防拔卡/上传竞态）
  - `main/ambient/wav_source.h` / `main/ambient/wav_source.cpp`（支持 `loop=false` 供录音单次回放）
  - `main/ambient/ambient_library.h` / `main/ambient/ambient_library.cpp`（新增 FreeRTOS 互斥锁与按值拷贝 `library_copy_by_id()`）
  - `main/ambient/ambient_state_logic.h`（新增：环境音 UI 与引擎状态同步纯逻辑头，支持宿主单测）
- **板级、电池、存储、电源与网络**：
  - `main/board/battery_logic.h`（新增：电池电压有效窗与充电/USB 解耦纯逻辑）
  - `main/board/board.h` / `main/board/board.cpp`（区分 `ChargeState` 与 `usb_connected`，读取失败返回 `valid=false` 而非 `0%`）
  - `main/storage/sd_manager.cpp`（`unmount()` 前先调用 `AudioEngine::stop_and_wait_idle(3000)` 并加互斥保护）
  - `main/power/power_manager.cpp`（睡眠定时仅在引擎确认 `Playing` 时生效；`motion_wake==false` 时跳过 160ms BMI270 I2C 轮询）
  - `main/net/wifi_manager.cpp`（锁内拷贝目标凭据并在栈上擦除临时明文密码字符串）
  - `main/app_main.cpp`（新增 `pr_rec_*` 串口诊断命令、ES8311 ADC 寄存器输出、`pr_put_begin` 前停音频）
- **UI、字库与构建配置**：
  - `main/ui/screens_recorder.cpp`（新增：替换 `screens_placeholders.cpp` 录音占位页，支持波形/电平、暂停/恢复、列表回放与二次确认删除）
  - `main/ui/screens_battery.cpp`（新增：独立「电池与电源」详情页，1.5s 亮屏局部刷新，熄屏零唤醒）
  - `main/ui/screens_ambient.cpp`（彻底重构列表光标/预览项/请求曲目/权威播放曲目同步逻辑）
  - `main/ui/screens_settings.cpp`（新增索引 2「电池与电源」入口，快捷键 `3`）
  - `main/ui/ui_manager.h` / `main/ui/ui_manager.cpp`（`std::atomic<bool>` 消费-在-绘制前防丢帧、状态栏标题保留、`Space` 键优先级与电池图标语义修复）
  - `main/ui/screens_home.cpp`、`main/ui/screens_placeholders.cpp`、`main/CMakeLists.txt`
  - `assets/i18n/zh_CN.json`、`main/ui/i18n_zh.h`、`main/ui/font/zh_font_data.c`、`tools/fontgen/out/*`、`dependencies.lock`
- **宿主测试**：
  - `tests/test_stage3_host.cpp`（Stage 3 WAV 头/块写入/断电恢复边界测试）
  - `tests/test_audit_regressions_host.cpp`（已知问题 001、002 及并发原子 dirty flag 回归测试）

---

## 3. 已知问题根因与修复摘要（详见 `STAGE3_FIX_REPORT.md`）

1. **已知问题 001（环境音选曲与播放页显示不一致）**：
   - **根因**：`screens_ambient.cpp` 仅用单一 `s_sel_idx` 混用列表光标与播放项，`ui_manager.cpp` 全局 `Action::PlayPause`（Space）直接走暂停/恢复而非从列表开播高亮项，`s_dirty_full` 非原子且在渲染完成后清零导致并发丢刷新，且 `AudioEngine` 未区分「请求曲目」与「已确认播放曲目」。
   - **修复**：引入 `requested_ambient_id` + `ambient_req_seq` 与 `Buffering` 状态；连续 `StartAmbient` 命令自动合并取最新；失败时清零 `active_ambient_id` 并显示真实错误；UI 严格区分列表光标、浏览项与引擎权威状态；`s_dirty_full`/`s_dirty_status` 改为 `std::atomic<bool>` 并在绘制前 `exchange(false)`；`Space` 键在环境音页统一走 `ambient_toggle_or_start_selected()`。
2. **已知需求 002（独立「电池与电源」详情页）**：
   - **实现**：复用现有 `M5.Power` / `board::read_battery()`，新增 `main/ui/screens_battery.cpp` 与 `battery_logic.h`；显示大字体剩余百分比、电量图形、电池电压（mV）、独立充电状态（Cardputer-ADV `pmic_adc` 无法测充电电流/状态，明确显示「未知(硬件不支持)」）、独立 USB 连接状态及估算值说明；仅亮屏且非帮助页时每 `1.5s` 局部刷新，熄屏后绝不唤醒屏幕；读取异常显示「未知」而非 `0%`。
3. **其余联合审计修复**：
   - **P0 全部修复（3/3）**：UI 脏标志并发丢失（P0-01）、SD 卸载/串口上传与音频任务并发文件句柄冲突（P0-02，且避免 `audio_task` 自等死锁）、`ambient_library` 跨任务无锁访问 `std::vector`（P0-03）。
   - **P1 全部修复（5/5）**：含 001/002、状态栏周期刷新标题丢失（P1-03）、Wi-Fi 临时密码内存清理与锁保护（P1-04）、Space 键优先级统一（P1-05）。
   - **P2 修复 2/3**：SD 状态刷新/卸载互斥（P2-02）、关闭拿起亮屏时跳过 BMI270 I2C 轮询（P2-03）；`rec_writer_task` 的 `2 KiB` 静态写缓冲（P2-01）为避免堆碎片刻意保留。

---

## 4. 验证与测试汇总（严格区分已验证与待真机验证）

| 类别 | 项目 | 通过 | 失败 | 未执行 | 说明 |
|---|---|---:|---:|---:|---|
| 静态检查 | 中文字库覆盖 (`gen_i18n.py` + `gen.sh`) | 1 | 0 | 0 | 323 条 i18n 字符串，S12/S16/S20 共 `527,580` B，**0 缺字** |
| 静态检查 | 敏感凭据与密钥扫描 | 1 | 0 | 0 | 源码、配置、报告中无明文 Wi-Fi 密码或 API Key |
| 自动化宿主测试 | `tests/test_stage2_host.cpp` | 1 | 0 | 0 | `-Wall -Wextra -Werror`，全部通过 |
| 自动化宿主测试 | `tests/test_stage3_host.cpp` | 1 | 0 | 0 | WAV 头/写入/断电 `.tmp` 恢复 4 场景全通过 |
| 自动化宿主测试 | `tests/test_audit_regressions_host.cpp` | 6 | 0 | 0 | 覆盖连切、快切、播放失败、暂停恢复、重进页面、电池解耦与原子刷新 |
| 编译检查 | `idf.py build` + `size` (`6fa4da2`) | 1 | 0 | 0 | `ESP-IDF v5.5.3`，零错误，无 `-dirty` |
| 用户既有实机反馈 | Stage 1–2 基础功能 | 3 | 0 | 0 | 中文 UI、Wi-Fi 连接、环境音外放正常（由用户实测反馈） |
| 实体设备测试 | Stage 3 录音/回放 + 001/002 实机验收 | 0 | 0 | **11 项** | 云端沙箱无本地 USB/串口，全部标记为 **「待真机验证」** |

---

## 5. 尚未解决/延后项与原因

- **P2-01（刻意保留）**：`rec_writer_task` 内的 `2 KiB` 静态 `chunk_buf` 仅占 `.bss`，可避免频繁堆分配导致无 PSRAM 设备碎片化。
- **P3 建议项（记录备查，按规范不扩围）**：见 `STAGE1_3_AUDIT_REPORT.md`（如未来 Stage 4 引入 `CONFIG_MBEDTLS_DYNAMIC_BUFFER`、录音列表超多文件时分页缓存优化等）。
- **本地实体设备直连**：见 `LOCAL_DEVICE_CONNECTION_REPORT.md`，云端沙箱无法访问用户本地 `/dev/ttyACM*`，因此全部真机测试项留待独立复审后由用户在本地 Linux 端刷机验证。

---

## 6. 固件资源与 SHA-256 校验清单（Commit `6fa4da2`）

- **静态占用**：`pocket-radio-os.bin` = `1,632,944` B（`app` 分区余 `74%`），静态 DIRAM = `132,311 / 341,760` B（`38.71%`，余 `209,449` B），IRAM = `16,384 / 16,384` B（`100.0%`）。
- **固件二进制 SHA-256**：
  - `firmware_release/pocket-radio-os.bin` (`0x10000`): `2f7124901a6f925bf042b6fd77fec58096e3059e612f08f74b51c024ebeedc7e`
  - `firmware_release/bootloader.bin` (`0x0`): `cdd684f467899943b9b211f3b423a1d178a87eede688b0ac08c95d1eb5b2c7f1`
  - `firmware_release/partition-table.bin` (`0x8000`): `fabcbebf733457e9706b46544b2a1cb9672a8e1ce626f5dc7d7e6fb4738d5b0e`
- **增量烧录命令（待复审通过且用户授权后在本地 Linux 执行；严禁 `erase-flash`）**：
  ```bash
  # 将 /dev/ttyACM0 替换为实际 Cardputer-ADV 串口（303a:1001）
  esptool.py --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
    --before default_reset --after hard_reset write_flash \
    --flash_mode dio --flash_freq 80m --flash_size 8MB \
    0x0 firmware_release/bootloader.bin \
    0x8000 firmware_release/partition-table.bin \
    0x10000 firmware_release/pocket-radio-os.bin
  ```

---

## 7. 实体设备真机验收操作清单（全部「待真机验证」）

1. **基础回归**：`pr_status` 确认屏幕 `240x135`、Wi-Fi 自动重连、SD 卡挂载、NVS 凭据未丢失。
2. **已知问题 001（环境音一致性）**：在环境音列表连续选择第 2、3、7 项并按 `OK` 或 `Space` 播放；快速切歌；在列表按返回不改变当前播放项；暂停/恢复；退出环境音页再重进，确认标题与实际发声完全一致。
3. **已知需求 002（独立电池详情页）**：进入 `系统设置 -> 电池与电源`（或快捷键 `3`），确认大字体百分比、图形、电压 `mV`、充电状态显示「未知(硬件不支持)」、独立 USB 状态、估算说明；观察 1.5s 局部刷新无明显闪烁；等待自动熄屏后确认不会因刷新而亮屏；拔插 USB 观察状态更新。
4. **Stage 3 录音机核心**：执行 `pr_rec_start`（或 UI 开始录音），对着麦克风说话 5–10 秒，观察实时电平/波形，测试暂停/恢复，再执行 `pr_rec_stop`，确认生成 `/sd/pocketradio/recordings/REC_XXXXXX.wav` 且无底噪残留。
5. **Stage 3 录音回放与删除**：执行 `pr_rec_list` 与 `pr_rec_play 0`（或 UI 列表回放），确认人声清晰无异常失真；测试二次确认删除，确认文件安全移除。
6. **Stage 3 断电 `.tmp` 恢复**：录音中途按硬复位或断电重启，确认开机自动将有效 `.tmp` 恢复为 `.wav` 且可在列表中正常播放。
7. **资源与互斥**：在录音中、录音后、环境音切换后分别执行 `pr_audio_status` 与 `pr_status`，记录 `heap_free`、`heap_largest`、`stack_hwm` 与 `pr_codec_regs`，确认无内存泄漏、无 I2S 冲突。

---

## 8. 是否具备进入 Stage 4 的技术条件

- **静态代码、并发安全、字库覆盖与内存余量层面**：**具备**。Stage 1–3 所有已确认 P0/P1 问题均已修复并通过宿主回归测试，静态 DIRAM 剩余 `204.5 KiB`、`app` 分区剩余 `74%`。
- **端到端工程准入层面**：**条件具备（需先完成两项前置门槛）**：
  1. GPT-6.2 独立复审通过本交付包；
  2. 用户在实体 Cardputer-ADV 上完成上述真机验收清单（尤其是 ES8311 无 MCLK 模式下麦克风 ADC 实测电平与录音清晰度、已知问题 001/002 真机确认）。
- 在上述两项完成并获得用户明确授权之前，**不进入 Stage 4**。
