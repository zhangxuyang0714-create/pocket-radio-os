# Pocket Radio OS — Stage 6 系统集成、压测与资源报告（STAGE6_INTEGRATION_REPORT）

- 对应阶段：Stage 6（全功能系统集成、资源核算与云端压测验收）
- 目标平台：M5Stack Cardputer-ADV（ESP32-S3FN8，无 PSRAM，8MB Flash）
- 工具链：ESP-IDF v5.5.3（`xtensa-esp-elf` 14.2.0）
- 最高验证等级：`BUILD_PASS` / `HOST_TEST_PASS` / `EMULATOR_PASS` / `MOCK_TEST_PASS`（实机验收为 `HARDWARE_PENDING`）

## 1. 系统集成完成度

- **占位页完全退役**：删除 `main/ui/screens_placeholders.cpp`，5 大核心功能模块（环境音、录音机、网络电台、声音合成器、设置与电池电源）全部接入正式页面。
- **单一音频所有者**：`AudioEngine` 统一仲裁 `Ambient`、`Recorder`、`Radio`、`Synth` 四种音频模式，任意模式切换前均执行干净停机与资源释放，确保 I2S / ES8311 永不冲突。
- **i18n 与中文字库 0 缺字**：
  - `assets/i18n/zh_CN.json` 共 **341 条**中文文案（`about_fw = "固件: 阶段六完整版 v1.0"`）；
  - 经 `python3 tools/i18n/gen_i18n.py` 与 `./tools/fontgen/gen.sh` 重新生成 `main/ui/i18n_zh.h` 与 `main/ui/font/zh_font_data.c`；
  - 字库覆盖：**0 缺字**（S12/S16 共 3880 字形，S20 共 481 字形，Flash 占用 `529,800 B`）。
- **全局交互与帮助体系**：`H` 键帮助浮层覆盖全部 5 个模块；统一 `KeyBinding` 表与页面快捷键无冲突。

## 2. 跨模块压测与回归测试（`HOST_TEST_PASS` / `EMULATOR_PASS`）

| 测试套件 | 覆盖范围 | 结果 | 日志路径 |
|---|---|---|---|
| `tests/test_stage2_host.cpp` | 白/粉/棕噪声统计特性与 WAV 源解析 | **PASS** | `sim/evidence/legacy_host_tests.log` |
| `tests/test_stage3_host.cpp` | WAV 头构造、块回填、4 样本 `.tmp` 断电恢复（恢复 2、跳过 2、失败 0） | **PASS** | `sim/evidence/legacy_host_tests.log` |
| `tests/test_audit_regressions_host.cpp` | 已知问题 001（环境音连续/快速切歌、取消、报错恢复、录音互不干扰）与 002（电池分类、不唤醒熄屏） | **PASS (6/6)** | `sim/evidence/legacy_host_tests.log` |
| `sim/run_cloud_suite.py` | 8 页真实中文字库截图、9 项 HTTP 电台故障矩阵、公网实流解码、3 项合成器声学验证、**60 次跨模式切换压测** | **PASS (18/18, FAIL=0)** | `sim/evidence/cloud_suite_raw.log` |

## 3. 最终固件资源核算（对比 Stage 3 基线）

数据来源：最终 `idf.py build size size-components`（包含 `AUDIT-S4-01` 修复后重新编译结果）。

### 3.1 静态内存与 Flash 对比

| 指标 | Stage 3 审计基线 (`d4780dc`) | Stage 6 最终固件 | 增量 | 剩余 / 状态 |
|---|---|---|---|---|
| `bootloader.bin` (`0x0`) | `20,832 B` (`0x5160`, 36% free) | `20,832 B` (`0x5160`, 36% free) | `0 B`（SHA-256 完全一致） | 安全 |
| `partition-table.bin` (`0x8000`) | `3,072 B` | `3,072 B` | `0 B`（SHA-256 完全一致） | 安全（未改分区表） |
| `pocket-radio-os.bin` (`0x10000`) | `1,632,944 B` (74% free) | `2,038,768 B` (`0x1f1bf0`, 68% free) | `+405,824 B` | 6 MB app 分区剩余 `4,252,688 B` (68%) |
| **DIRAM 静态占用** | `132,311 / 341,760 B` (`38.71%`) | `144,223 / 341,760 B` (`42.20%`) | `+11,912 B` | **剩余 `197,537 B` (~192.9 KiB) 可用堆** |
| **IRAM** | `16,384 / 16,384 B` (`100.0%`) | `16,384 / 16,384 B` (`100.0%`) | `0 B` | 已满（溢出自动落入 DIRAM） |
| `libmain.a` 总计 | — | `652,505 B` (DIRAM `14,900 B`, Flash Code `97,455 B`, Flash Data `540,150 B`) | — | 529.8 KiB 为中文字库 `.rodata` |

### 3.2 最终烧录二进制 SHA-256 清单
- `build/bootloader/bootloader.bin` (`0x0`): `cdd684f467899943b9b211f3b423a1d178a87eede688b0ac08c95d1eb5b2c7f1`
- `build/partition_table/partition-table.bin` (`0x8000`): `fabcbebf733457e9706b46544b2a1cb9672a8e1ce626f5dc7d7e6fb4738d5b0e`
- `build/pocket-radio-os.bin` (`0x10000`): `e667b7aab9e2a6cfc19540893625a0076b89e0b24f5d8583177644f6783d6520`

### 3.3 无 PSRAM 动态 Heap 预算分析（理论估算，须真机 `pr_status` 实测确认）
- 启动后剩余 DIRAM 理论上限：`~192.9 KiB`（扣除 Wi-Fi 驱动动态缓冲约 `45–60 KiB` 后约剩 `130–145 KiB`）。
- 网络电台按需开销：`radio_net_task` 栈 `6 KiB` + `ByteRingBuffer` `16 KiB` + `esp_http_client` 缓冲 `~8 KiB` + HTTPS mbedTLS 会话 `~40–55 KiB`（HTTP 电台无 TLS 开销）。
- **结论**：HTTP 电台动态内存余量充足（预估剩余 `>95 KiB`）；HTTPS 电台在无 PSRAM 条件下预计剩余 `40–60 KiB`，属于可运行但需重点真机监控区间（详见 `KNOWN_ISSUES_AND_RISKS.md`）。
