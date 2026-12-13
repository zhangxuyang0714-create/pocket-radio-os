# Stage 3 审计整改与已知问题修复报告 (`STAGE3_FIX_REPORT.md`)

- **修复前检查点 Commit**：`784f934`
- **修复后代码 Commit**：`6fa4da2`
- **整改原则**：仅修复两个用户已知问题及已确认的 P0/P1（及低风险 P2）问题，不改动分区表，不提前开发 Stage 4–6。

## 1. 已知问题 001：环境音选曲与播放状态不一致（AUDIT-P1-01 + AUDIT-P0-01）

### 根因（基于实际源码验证）
1. **状态混用**：`screens_ambient.cpp` 仅用单个 `s_sel_idx` 同时表示列表光标与播放页显示曲目，`render_now_playing()` 直接渲染 `s_sel_idx` 而非 `AudioEngine` 权威状态。
2. **跨任务脏标记丢刷新（AUDIT-P0-01）**：`ui_manager.cpp` 的 `s_dirty_full` 为非原子 `bool`，且在 SPI LCD 渲染结束后清零，导致高优先级 `audio_task` 在渲染期间触发的 `mark_dirty(true)` 被吞掉，页面永久停留在切歌前状态。
3. **全局空格键抢占**：`ui_manager.cpp` 在分发给 `handle_ambient()` 之前拦截 `Action::PlayPause`，导致用户在环境音列表选中第 2 首按空格时暂停了正在播放的第 1 首。
4. **异步入队与确认启动未区分**：`AudioEngine::start_ambient()` 仅表示入队成功；`AudioStatus` 缺少 `requested_ambient_id`，快速连切未合并命令队列；切歌失败或异步切换期间重入页面时状态易回退；`NavLeft/NavRight` 未校验 `SourceKind::Ambient`，可能误判 Stage 3 录音回放状态。

### 修改方案与影响范围
- **`main/ambient/ambient_state_logic.h`（新增）**：抽离纯 C++17 状态裁决函数 `resolve_ambient_view()`、`authoritative_ambient_id()`、`is_ambient_playing_or_paused()`，严格区分列表光标（`list_cursor`）、停止态预览曲目（`preview_id`）、请求切换曲目（`requested_ambient_id`）与引擎确认曲目（`active_ambient_id`）。
- **`main/audio/audio_engine.h/.cpp`**：
  - `AudioStatus` 新增 `requested_ambient_id` 与 `ambient_req_seq`。
  - `start_ambient()` 入队成功后标记 `Buffering` 与 `requested_ambient_id`，不提前伪造 `active_ambient_id`；入队失败返回 `false` 并由 UI 提示队列忙。
  - `audio_task_fn` 收到 `StartAmbient` 时合并队列中连续的旧 `StartAmbient` 命令，快速切歌直达最终目标曲目。
  - 播放/打开失败时将 `active_ambient_id` 置 `0`、`requested_ambient_id` 保留失败曲目 ID、`state = Error` 并携带真实错误文案，绝不继续显示正在播放。
- **`main/ui/screens_ambient.cpp`**：播放页以 `resolve_ambient_view()` 裁决后的引擎权威状态为准；列表页取消返回（`Back`）不再篡改播放页显示；列表页按 `OK` 或 `Space` 均播放高亮曲目并退出列表；切歌/暂停恢复仅作用于 `SourceKind::Ambient`，不影响 Stage 3 录音与回放。
- **`main/ui/ui_manager.cpp`**：`s_dirty_full` / `s_dirty_status` 改为 `std::atomic<bool>`，渲染前使用 `exchange(false, acq_rel)` 原子消费；`ScreenId::Ambient` 下 `Action::PlayPause` 优先交由 `ambient_toggle_or_start_selected()` 处理。
- **`main/power/power_manager.cpp`**：睡眠定时器改为监听 `AudioEngine` 确认进入 `Playing` 后自动武装，失败或停止自动复位。

### 回归验证
- 宿主单测 `tests/test_audit_regressions_host.cpp` 全量通过（连续切歌、快速连切合并、列表取消返回、重入同步、播放失败、暂停恢复、与 Stage 3 录音回放隔离）。实机按键交互 **待真机验证**。

## 2. 已知需求 002：新增独立「电池与电源」详情页（AUDIT-P1-02）

### 硬件核查依据
- 核查 `managed_components/m5stack__m5unified/src/utility/Power_Class.inl`：Cardputer-ADV 使用 `pmic_adc`（GPIO10 分压 ADC 测压，比例 `2.0f`），**无 PMIC 充电状态寄存器**，`M5.Power.isCharging()` 返回 `charge_unknown`；`usb_serial_jtag_is_connected()` 仅反映 USB 主机数据连接，不能等同于电池充电。

### 修改方案与影响范围
- **`main/board/battery_logic.h`（新增）** + **`main/board/board.h/.cpp`**：
  - 扩展 `board::BatteryInfo` 增加 `valid` 与 `ChargeState`（`Unknown` / `Charging` / `Discharging`）。
  - 有效电压窗口 `[2000, 5200] mV` 且 `raw_level >= 0`；读取失败或超范围时 `valid=false, level_pct=-1`，绝不伪造 `0%`。
  - 充电状态严格来自 `M5.Power.isCharging()`，与 `usb_connected` 彻底解耦。
- **`main/ui/screens_battery.cpp`（新增）** + **`main/ui/screens_settings.cpp` / `ui_manager.h/.cpp` / `app_main.cpp` / `CMakeLists.txt`**：
  - 系统设置中新增「电池与电源」入口（支持方向键+OK 及数字键 `3` 直达，右侧显示百分比或「未知」）。
  - 页面展示：S20 大字体电量百分比（或「未知」）、几何电池图形、电压（`mV`）、充电状态（`充电中` / `放电中` / `未知(硬件不支持)`）、独立显示的 USB 连接状态（`已连接` / `未连接`）、以及「电量由电压估算，仅供参考」说明（读取失败时提示「电量读取失败」）。
  - 亮屏时每 `1.5s` 通过 `ui::strip()` 局部刷新，无整屏闪烁；熄屏（`screen_on == false`）或帮助页覆盖时严格跳过刷新，绝不唤醒屏幕。
  - 修复状态栏电池图标、键盘诊断页与关于页中原先 `is_charging || usb_connected` 的错误混淆。
  - 新增 14 条中文文案纳入 `assets/i18n/zh_CN.json` 并重新生成 `i18n_zh.h` 与中文字库（0 缺字）。

### 回归验证
- 宿主单测 `tests/test_audit_regressions_host.cpp` 验证有效读数、失败/超界返回未知、USB 与充电分离、熄屏永不触发刷新全部通过。实机电压/USB插拔表现 **待真机验证**。

## 3. 其他已修复的审计问题（P0 / P1 / P2）

| 编号 | 级别 | 根因 | 修改文件 | 修复方式 |
| :--- | :---: | :--- | :--- | :--- |
| `AUDIT-P0-02` | P0 | SD 卸载/重检/格式化及 `pr_put_begin` 未等待音频/录音关闭文件句柄 | `main/audio/audio_engine.h/.cpp`, `main/storage/sd_manager.cpp`, `main/app_main.cpp` | 新增 `AudioEngine::stop_and_wait_idle(3000)`（带 `audio_task` 防自锁保护），在 `sd::unmount()` 与 `pr_put_begin` 前统一调用 |
| `AUDIT-P0-03` | P0 | `ambient::reload_library()` 与 `audio_task` 并发读写 `s_items` 无锁 | `main/ambient/ambient_library.h/.cpp`, `main/audio/audio_engine.cpp` | 增加 FreeRTOS 互斥锁与按值拷贝查询 `library_copy_by_id()` |
| `AUDIT-P1-03` | P1 | 1s 状态栏刷新覆盖页码徽章（如 `1/2`） | `main/ui/ui_manager.cpp` | 缓存上次渲染的标题与徽章，状态栏局部刷新时原样保留 |
| `AUDIT-P1-04` | P1 | `wifi_manager.cpp` 锁外读目标凭据且未擦除临时密码副本 | `main/net/wifi_manager.cpp` | 在锁内拷贝 `ssid/pass`，使用后立即 `std::fill(..., '\0')` 擦除 |
| `AUDIT-P2-02` | P2 | `sd::refresh_space()` 跨任务无锁修改 `s_info` | `main/storage/sd_manager.cpp` | 为 `refresh_space()` 与 `unmount()` 增加互斥锁 |
| `AUDIT-P2-03` | P2 | `motion_wake=false` 时仍每 160ms 轮询 BMI270 I2C | `main/power/power_manager.cpp` | `motion_wake=false` 时直接跳过 `board::read_imu()` |
