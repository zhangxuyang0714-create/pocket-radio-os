# Pocket Radio OS — GPT-6.2 独立复审整改报告（RC1 + RC2）

- **当前项目状态**：**`RC2 — READY FOR CONTROLLED HARDWARE VALIDATION`**
- **适用交付包**：`pocket-radio-os-stage6-final-rc2.zip`
- **基线保护**：Stage 3 审计基线标签 `stage3-audited-baseline`（`d4780dc`）及 `stage3_rollback/` 二进制完整保留。

---

## 一、RC1 核心整改复核结论（已获 GPT-6.2 源码认可）

1. **P0-01 网络电台任务生命周期安全**（`SOURCE_REVIEW` / `HOST_TEST_PASS` / `BUILD_PASS`）：通过 `main/audio/session_lifecycle.h` 的引用计数 `RadioSession`、单调递增 `generation` ID 与 `SessionZombieGuard`，确保旧网络任务未确认退出前绝不释放其环形缓冲区/会话对象，超时时锁定音频引擎为安全错误态并拒绝新会话；HTTP 单次超时收紧至 `2500 ms`（停止等待 `3500 ms`）。
2. **P0-02 录音写入任务退出及文件安全**（`SOURCE_REVIEW` / `HOST_TEST_PASS` / `BUILD_PASS`）：通过引用计数 `RecorderSession` 与严格退出等待（`3000 ms`），仅在写入任务确认退出后才排空缓冲并 finalize；超时时调用 `WavRecorderWriter::close_preserve_tmp()` 保留 `.tmp` 供开机恢复，不并发操作文件句柄或释放缓冲区。
3. **P1-01 有界网络重连策略**（`SOURCE_REVIEW` / `HOST_TEST_PASS` / `MOCK_TEST_PASS`）：通过 `RadioReconnectPolicy` 引入稳定播放窗口（`30 s` 且 `>= 32 KiB`）才清零连续失败计数，限制连续重连 `<= 3` 次、单会话总重连 `<= 8` 次，阶梯退避 `500 / 1500 / 3000 ms`，第 2 次尝试自动切换备用 URL。
4. **P1-02 与 P2-01 云端测试真实性与可移植性**（`HOST_TEST_PASS` / `MOCK_TEST_PASS`）：移除 `sim/run_cloud_suite.py` 硬编码用户路径，全量宿主测试在 **ASan + UBSan + LSan** 与 **ThreadSanitizer** 下运行，严格区分 `HOST_TEST_PASS` / `MOCK_TEST_PASS` / `BUILD_PASS` / `HARDWARE_PENDING`。

---

## 二、RC2 最终交接整改明细

### 1. 本地自动验收脚本串口协议全面对齐（`tools/local_hw_verify.py`）

对照 `main/app_main.cpp` 中的 `handle_serial_cmd()` 逐条核对并修正全部协议偏差：
- 移除固件中不存在的 `help` 命令；
- `pr_audio_ambient 1` -> `pr_audio_play 1`；
- `pr_rec_list` -> `pr_rec_ls`；
- `pr_radio_list` -> `pr_radio_ls`；
- `pr_synth_list` -> `pr_synth_ls`；
- `pr_synth_start 1` -> `pr_synth_play 1`。

### 2. 自动验收判据严格化与模拟串口单元测试（`tools/local_hw_verify.py` + `tests/test_local_hw_verify.py`）

- 在 `CMakeLists.txt` 显式定义 `PROJECT_VER "0.6.0-rc2"`，并在 `main/app_main.cpp` 的 `pr_status` 响应中增加 `fw_ver=%s app_sha=%s`（基于 `esp_app_get_description()`），提供确定性的固件版本与二进制标识核对；
- 严格解析 `heap_free`、`heap_largest`、`heap_min`、`fw_ver`、`app_sha`，缺失任一必填字段立即 `FAIL`，绝不静默通过；
- 明确校验 `ok=1`，`ok=0` 直接判为 `FAIL`；
- 所有异步状态切换改为有截止时间的状态轮询（`poll_until`），按 `AudioState` 枚举核验：
  - 环境音：`state == Playing (3)` 且 `id == req_id == 1`；
  - 录音机：对比录音前后 `pr_rec_ls` 快照，等待保存回到 `Idle (0)` 且确认**新增** `.wav` 文件（`size_bytes > 44`, `duration_ms > 0`），绝不将已有旧录音文件计为成功；
  - 网络电台：`state == Playing (3)`、`id == radio_id`、`rate > 0`、`kbps > 0`、`err == "-"`；
  - 合成器：`state == Playing (3)`、`preset == 1`，以及 `pr_synth_gain 0 80` 后 `g0 == 80`；
- 新增 `tests/test_local_hw_verify.py`（8 项 `unittest` 用例），使用模拟串口覆盖正常响应、`ok=0` 拒绝、串口超时、错误版本/缺失字段、低内存及各类状态不一致，**8/8 PASS**。

### 3. 烧录与 SD 卡保护加固（`tools/local_flash_and_backup.sh`）

- 读取设备 `0x8000` 实时分区表后，若与目标分区表不一致，**默认直接停止并报错**，不再自动升级为三文件全写；仅当用户显式传入 `--full-write` 并交互输入 `yes` 授权后才允许修改 Bootloader 与分区表；
- `--sync-sd` 默认**绝不覆盖已有 `stations.json`**（以及 `wifi.json`、`favorites.json`、`presets.json`、`recordings/`）；新增 `--merge-stations`（非破坏性 JSON 合并）与 `--overwrite-stations`（先备份并要求交互输入 `yes` 确认）；
- 8MB Flash 备份完成后，强制验证文件大小严格等于 `8,388,608` 字节并生成 `chmod 600` 的 `.sha256` 清单且执行 `sha256sum -c` 通过后才进入写入确认；
- 继续禁止 `erase_flash`、保留 `--rollback-stage3`、先完成目标设备验证再要求用户授权。

### 4. 录音僵尸态对 SD 卸载/重启/存储操作的最小范围安全防护（`SOURCE_REVIEW` / `HOST_TEST_PASS` / `BUILD_PASS`）

审计发现此前 `AudioEngine::stop_and_wait_idle()` 在 `AudioState::Error` 状态下会直接返回 `true`，且 `sd::unmount()`、`pr_reboot`、`pr_put_begin`、`pr_sd_format_dedicated_2gb` 未拦截仍存活的 `rec_writer` 僵尸任务。RC2 补充最小范围安全防护：
- `SessionZombieGuard` 新增无锁原子标志 `rec_zombie_live_` / `radio_zombie_live_`；
- `AudioEngine::stop_and_wait_idle()` 在存在活跃僵尸任务时绝不返回 `true`，超时返回 `false`；
- `sd::unmount()` 返回 `bool`，若 `stop_and_wait_idle` 失败或 `AudioEngine::has_live_rec_zombie()` 为真则拒绝卸载 FATFS，防止并发卸载导致文件系统损坏或崩溃；
- `sd::detect_and_mount()`、`sd::initialize_dedicated_card()`、`sd::run_storage_check()`、`pr_reboot`、`pr_put_begin`、`pr_sd_format_dedicated_2gb` 均在录音写入任务未安全退出时拒绝执行并返回明确错误码；
- 新增宿主回归测试 `test_rc2_storage_guard_blocks_on_rec_zombie`（ASan + TSan 双通过）。

### 5. 环境音素材日志诚实标注与 60 秒真实持续压测

- 更新 `tests/test_stage2_host.cpp`，当 `sd_payload/pocketradio/ambient` 下无真实 `.wav` 素材时，明确输出 `NOT_VERIFIED: 0 real ambient WAV files present in sd_payload/pocketradio/ambient (synthetic WAV decode tested separately; real ambient WAV assets pending)`，不再打印易误解的 `Verified 0 real WAV files`；
- 执行完整 RC2 云端测试套件 `python3 sim/run_cloud_suite.py`：**`PASS=25, FAIL=0`**（原始日志：`sim/evidence/cloud_suite_raw.log`）：
  - 标准多线程生命周期压测（ASan+UBSan+LSan）：`cycles=391 elapsed=3.003s zombies=0`；
  - 标准多线程生命周期压测（ThreadSanitizer）：`cycles=363 elapsed=3.002s zombies=0`；
- 额外执行 **60 秒真实持续运行**的多线程生命周期压测（ASan+UBSan+LSan，`detect_leaks=1:halt_on_error=1`，原始日志：`sim/evidence/rc2_stress_60s_raw.log`）：
  - **`cycles=7827 elapsed=60.003s zombies=0`**，0 泄漏、0 UAF、0 UB。

---

## 三、RC2 固件编译与资源统计（`BUILD_PASS`）

- ESP-IDF `v5.5.3`，目标芯片 `esp32s3`（`PROJECT_VER = 0.6.0-rc2`）：
  - `build/pocket-radio-os.bin`（`0x10000`）：`2,042,304 B`（`0x1f29c0`，6 MB App 分区剩余 `68%`），SHA-256 `5823836ddf2863031f5ce61d7ff04b7cc1bc9260d849bf9de09fe1c71e43c95f`
  - `build/bootloader/bootloader.bin`（`0x0`）：`20,832 B`，SHA-256 `cdd684f467899943b9b211f3b423a1d178a87eede688b0ac08c95d1eb5b2c7f1`（与 Stage 3 一致）
  - `build/partition_table/partition-table.bin`（`0x8000`）：`3,072 B`，SHA-256 `fabcbebf733457e9706b46544b2a1cb9672a8e1ce626f5dc7d7e6fb4738d5b0e`（与 Stage 3 一致）
  - `DIRAM`：`142,055 / 341,760 B`（`41.57%`，剩余 `199,705 B`）；`IRAM`：`16,384 / 16,384 B`（`100.0%`）；`Flash Code`：`1,084,756 B`；`Flash Data`：`833,460 B`。

---

## 四、测试边界声明

所有云端自动化测试均严格区分为 `HOST_TEST_PASS`（Linux 宿主测试）、`MOCK_TEST_PASS`（本地可控 HTTP Mock 服务器）与 `BUILD_PASS`（ESP-IDF 交叉编译）。实体 M5Stack Cardputer-ADV 上的外放声学、麦克风录音、Wi-Fi 射频、物理 microSD 读写及 LCD 视觉显示仍处于 **`HARDWARE_PENDING`**，待本地受控真机验收。
