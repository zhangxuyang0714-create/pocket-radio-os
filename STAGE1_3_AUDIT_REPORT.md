# Stage 1–3 完整联合审计报告 (`STAGE1_3_AUDIT_REPORT.md`)

- **审计对象**：Pocket Radio OS Stage 1–3 全量固件（基线 Stage 3 检查点 `784f934`，对比 Stage 2 基线 `ac46aeb`）
- **审计范围**：A. 系统架构与并发安全 / B. 音频系统 / C. UI 与键盘 / D. Wi-Fi 与数据存储 / E. 电源管理 / F. 硬件资源
- **整改后代码 Commit**：`6fa4da2`
- **当前状态**：`STAGE 3 AUDITED — WAITING FOR INDEPENDENT REVIEW`

## 1. 审计结论总览

| 严重级别 | 发现数量 | 本轮已修复 | 仅记录/留待后续 | 说明 |
| :---: | :---: | :---: | :---: | :--- |
| **P0** | 3 | 3 | 0 | 跨任务非原子 UI 脏标记丢刷新、SD 卸载/格式化与音频句柄并发冲突、环境音库并发重分配悬垂指针 |
| **P1** | 5 | 5 | 0 | 已知问题 001（环境音选曲与播放状态不一致）、已知需求 002（独立电池详情页及 USB/充电混淆修复）、状态栏 1s 刷新覆盖页码徽章、Wi-Fi 密码副本并发读取与未擦除、录音列表空格快捷键一致性 |
| **P2** | 3 | 2 | 1 | `sd::refresh_space()` 跨任务互斥保护（已修）、`motion_wake=false` 时跳过 160ms IMU I2C 轮询（已修）、`rec_writer_task` 2 KiB 静态块缓冲（保留防碎片，见资源报告） |
| **P3** | 4 | 0 | 4 | 未来可选优化建议，未扩大本轮开发范围 |

## 2. 分维度审计详情

### A. 系统架构与并发安全
- **模块职责**：`board`（底层硬件/I2C锁/电池/IMU）、`keys` + `KeyRouter`（唯一键位表）、`sd_manager`、`wifi_manager`、`AudioEngine`（唯一 I2S/ES8311 所有者）、`power_manager`、`ui_manager` 职责清晰，无多模块争抢音频硬件的情况。
- **[P0] AUDIT-P0-01**：`main/ui/ui_manager.cpp` 中 `s_dirty_full` / `s_dirty_status` 为非原子 `bool`，且 `render_if_needed()` 在耗时约 15–30ms 的 SPI LCD 渲染**完成后**才执行 `s_dirty_full = false`。当高优先级 `audio_task`（prio 6）在渲染期间完成切歌并调用 `ui::mark_dirty(true)` 时，主循环渲染结束会直接清零脏标记，导致切歌完成后的新状态永久丢刷新。
- **[P0] AUDIT-P0-02**：`screens_sd.cpp` 与 `app_main.cpp` 在执行 SD 重新检测、专用卡初始化或 `pr_put_begin` 时直接调用 `sd::unmount()`（或仅等待 `is_playing_or_paused()` 而忽略 `is_recording()`），若此时 `AudioEngine` 正在播放 SD WAV 或录音写入，可能引发 FATFS VFS 异常或文件句柄崩溃。
- **[P0] AUDIT-P0-03**：`ambient::reload_library()` 在主任务中清空并重建 `std::vector<AmbientItem> s_items`，而 `audio_task` 通过 `library_find_by_id()` 持有裸指针并解引用，缺乏互斥保护。

### B. 音频系统
- ES8311 DAC/ADC 均遵循无 MCLK（BCLK 作为 MCLK）铁律，TX/RX 半双工严格互斥，切歌与暂停具备 20ms 抗爆音包络，停止后调用 `board::codec_off()`。
- **[P1] AUDIT-P1-01（用户已知问题 001）**：环境音选曲与播放页面状态不一致，根因为多点叠加（详见 `STAGE3_FIX_REPORT.md`）：
  1. `screens_ambient.cpp` 用单一 `s_sel_idx` 混用“列表浏览光标”与“正在播放曲目”，`render_now_playing()` 直接渲染 `s_sel_idx` 而非引擎确认状态。
  2. `ui_manager.cpp` 全局拦截 `Space`（`Action::PlayPause`）早于页面分发：在环境音列表选中第 2 首按空格时，因第 1 首仍在播放而直接暂停/恢复第 1 首，而非播放第 2 首。
  3. `AudioEngine::start_ambient()` 仅代表入队成功而非启动成功，未区分 `requested_ambient_id`（切换中）与 `active_ambient_id`（确认播放中），快速连续切歌未合并队列命令；且叠加 **AUDIT-P0-01** 丢刷新竞态，导致界面停留在切歌前状态。
  4. `ambient_screen_enter()` 在异步切换窗口重入时用旧 `active_ambient_id` 覆盖光标；`NavLeft/NavRight` 与 `ambient_toggle_or_start_selected()` 未区分 `SourceKind::Ambient` 与 `SourceKind::RecordingPlayback`。
  5. `power::on_playback_started()` 在命令入队时即触发，而非在音频引擎确认进入 `Playing` 后触发。

### C. UI 与键盘
- 确认全部键位定义严格基于 Cardputer-ADV 的 TCA8418（`0x34`）7×8 矩阵及唯一 `kKeyBindings[]` 表，未混用普通 Cardputer（74HC138）硬件配置；H 键全局帮助、中文 240×135 布局与状态栏一致。
- 已完成功能与占位功能区分明确：首页 5 入口中「环境音」「录音机」「系统设置（含 Wi-Fi/SD/电池与电源/键盘诊断/关于）」为实装功能；「网络电台」「声音合成」保留明确占位页，未提前实现 Stage 4–6。
- **[P1] AUDIT-P1-03**：`ui_manager.cpp` 每秒状态栏刷新调用 `draw_status_bar(title, nullptr)`，覆盖列表页原有的页码徽章（如 `1/2`、`2/3`），造成状态栏闪烁。
- **[P1] AUDIT-P1-05**：`Action::PlayPause` 在环境音列表模式下行为与直觉冲突，已统一交由页面上下文优先处理。

### D. Wi-Fi 与数据存储
- 敏感凭据扫描：全仓库源码、配置与脚本中**不存在**任何硬编码 Wi-Fi 密码、API Key 或敏感凭据；Wi-Fi 密码仅存于设备 NVS，UI 退出即清零。
- **[P1] AUDIT-P1-04**：`wifi_manager.cpp` 的 `connect_with_credentials()` 在锁外读取 `s_target_ssid`/`s_target_pass`，且 `on_wifi_event()` 中局部 `pass` 副本未在使用后清零。
- **[P2] AUDIT-P2-02**：`sd::refresh_space()` 同时被主任务与 `rec_writer_task` 调用，缺少互斥保护。
- 录音文件完整性与断电恢复：`.tmp` 每 5 秒回填头并 `fsync`，结束原子 `rename` 为 `.wav`，开机 `.tmp` 恢复先写 `.rec` 校验再重命名，符合防损设计。

### E. 电源管理
- **[P1] AUDIT-P1-02（用户已知需求 002）**：
  - 核查 `M5Unified` `Power_Class.inl` 确认 Cardputer-ADV 采用 `pmic_adc`（GPIO10 分压 ADC 读取电池电压），**硬件不支持充电状态寄存器**（`M5.Power.isCharging()` 固定返回 `charge_unknown`）。
  - 旧代码在状态栏、键盘诊断、关于页面均将 `bat.is_charging || bat.usb_connected` 混同为“充电中”，违背硬件事实；且 ADC 读取失败/超范围时 `getBatteryLevel()` 被钳位为 `0%` 而非“未知”。
  - 缺少独立的「电池与电源」详情页。
- **[P2] AUDIT-P2-03**：`power_manager.cpp` 在 `motion_wake == false` 时仍每 160ms 读一次 BMI270，产生无谓 I2C 流量与功耗。
- 录音期间休眠行为核查：录音期间自动熄屏按用户配置正常执行（降低功耗），录音在后台 `audio_task` + `rec_writer_task` 持续运行；睡眠定时器仅监听 `Playing/Paused`，不会误终止录音；新电池页在 `screen_on == false` 时严格跳过刷新，绝不唤醒屏幕。

### F. 硬件资源（无 PSRAM / 8MB Flash）
- 审计后固件静态 DIRAM 仅占 `38.71%`（剩余 `209,449 B`），App 分区剩余 `74%`（`4.44 MiB`），IRAM 维持 `100.0%`（零新增 `IRAM_ATTR`），为后续 Stage 4 网络电台（HTTP/TLS + 解码器）预留了充足内部 RAM 与 Flash 空间（详见 `STAGE3_RESOURCE_REPORT.md`）。

## 3. P3 未来可选优化建议（仅记录，本轮未实施）
1. **AUDIT-P3-01**：后续发布阶段可评估启用 NVS 加密保护已保存的 Wi-Fi 凭据。
2. **AUDIT-P3-02**：实机标定 Cardputer-ADV 锂电池放电曲线，用分段查表法替代 M5Unified 线性 `3300–4150 mV` 估算公式。
3. **AUDIT-P3-03**：录音机后续可增加麦克风增益挡位（低/中/高）或简单软限幅。
4. **AUDIT-P3-04**：进入 Stage 4 前根据实际电台流媒体码率调优 `mbedtls` 收发缓冲大小，确保无 PSRAM 下堆峰值可控。
