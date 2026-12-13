# Pocket Radio OS 开发进度日志

**当前阶段**: `STAGE 3 AUDITED — WAITING FOR INDEPENDENT REVIEW`（Stage 3 录音机与 Stage 1–3 联合审计整改已完成编译与宿主测试，待 GPT-6.2 独立复审及本机真机实测）  
**最后更新**: 2026-12-09  
**需求基线**: [docs/SPEC_V2.md](docs/SPEC_V2.md)

---

## 1. 阶段 0：工具链只读审计

| 工具 / 组件 | 状态 | 实测版本 / 路径 |
|---|---|---|
| ESP-IDF | 可用（需 source `export.sh`） | `ESP-IDF v5.5.5` (`~/esp/esp-idf-v5.5.5`，tag `v5.5.5`) |
| Xtensa 工具链 | 可用 | `xtensa-esp-elf-gcc (crosstool-NG esp-14.2.0_20260121) 14.2.0` |
| CMake / Ninja | 可用 | `cmake 4.2.3` / `ninja 1.13.2` |
| PlatformIO | 可用（未选为主框架） | `PlatformIO Core 6.2.0` (`~/.local/bin/pio`，`espressif32 @ 6.12.0` / `6.4.0`) |
| Python | 可用 | `Python 3.14.4`（IDF 虚拟环境 `~/.espressif/python_env/idf5.5_py3.14_env`） |
| esptool | 可用 | `esptool v5.6.0`（`~/.local/bin/esptool.py`） |
| Git | 可用 | `/usr/bin/git` (`2.53.0`) |
| `ffmpeg` / `ffprobe` | **缺失** | `command -v` 未找到（后续阶段 2/4 音频转码与电台核验需要） |

---

## 2. 本机已有 Cardputer / M5 相关工程（只读检查，未修改）

| 路径 | 框架类型 | 说明 |
|---|---|---|
| `<BASELINE_REPO>` | ESP-IDF v5.5.5 + 文档/实验 | 含 `tests/hw_baseline`（M5Unified 0.2.23 + M5GFX 0.2.30 实机测试记录：`HARDWARE_TEST_RESULTS.md`、`AUDIO_TEST.md`、`KEYBOARD_TEST.md`、`FONT_METRICS.md` 等） |
| `<BASELINE_REPO>/firmware/gemini_cardputer` | ESP-IDF v5.5.5 (`m5stack/m5unified 0.2.23`, `m5stack/m5gfx 0.2.36`) | 已有 ADV IDF 工程，含自定义 8MB `partitions.csv` 与 `sdkconfig.defaults` |
| `<BASELINE_REPO>/research/cardputer-deepseek-chat` | PlatformIO (`framework = arduino`, `espressif32@6.7.0`) | 早期 Arduino 研究原型（无音频解码） |
| `~/esp/muse-gadget-sdk/esp32/build-muse-m5stack-cardputer-adv` | CMake / Ninja (ESP-IDF 构建产物) | 已有 ADV 构建目录 |
| `~/code/m5-cardputer-adv` | ESP-IDF 研究仓库副本 | 与 `<BASELINE_REPO>` 同源 |
| `<BASELINE_REPO>/backups/flash-backup-before-tarot.bin` | 8MB Flash 镜像备份（2026-10-20） | 历史备份（8,388,608 字节） |

---

## 3. 硬件与串口识别（只读，未向串口发送任何数据）

- `/dev/ttyUSB*`：不存在。
- `/dev/ttyACM0`：存在（`crw-rw---- 1 root dialout`），但 `udevadm` 识别结果为：
  - `ID_VENDOR_ID=0e8d` (`MediaTek Inc.`)
  - `ID_MODEL_ID=2011` (`ID_MODEL=Android`, `ID_SERIAL=Android_Android_0123456789ABCDEF`)
- **结论**：当前 `/dev/ttyACM0` 为 Android/MediaTek 设备，**不是** Cardputer-ADV（ESP32-S3 USB-JTAG 通常为 `303a:1001`）。未执行 `esptool chip_id / flash_id / read_flash`，读取 Flash ID 与备份当前机内固件均需用户连接 Cardputer-ADV 并明确确认后再执行。

---

## 4. 参考仓库与许可证锁定（`references/sources.lock`）

所有 9 个阶段 0 参考仓库均已通过 `tools/fetch_references.sh` 拉取并锁定 commit（详情与许可证见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）：

| 目录 | 仓库 | Commit | 许可证 |
|---|---|---|---|
| `M5Cardputer` | `m5stack/M5Cardputer` | `bf64d3178ab43928fa02365fbe3937cec99716ad` | 根无 `LICENSE`（依赖 `M5Unified,M5GFX,IRremote,LibSSH-ESP32`） |
| `M5Unified` | `m5stack/M5Unified` | `fb20bf98cf73416bf15e004cd4b2237972900f7d` | MIT |
| `M5GFX` | `m5stack/M5GFX` | `504242a08f9f0518455596316cd83e92c66aeb10` | MIT（内含字库见 `efont/COPYRIGHT.txt` 等） |
| `adv-player` | `bigbag/cardputer_adv_player` | `62ced25fad65c4f8ff3319e2d6d9f35489daf4f7` | MIT（`lib/minimp3/minimp3.h` 为 CC0 1.0） |
| `webradio` | `halbeshuhn/Cardputer-WebRadio` | `90be175345d80ae6b8315872ff214b165efa6a00` | MIT (`v3.4.0/LICENSE`) |
| `webradio-sd` | `wusiu/WebRadio_WuSiU_Cardputer_Adv` | `5154d689dc34f6d40826c4aa312ff45ee079d65f` | MIT |
| `recorder-ref` | `bluedskim/cardputer_adv_firmware` | `50e4f36c0e6d73512c62e71f42aa7a2f117a63cf` | Apache-2.0 |
| `synth-ref` | `chongjiazhen/cardputer-synth` | `a999a6514c595d81c41e923e68886a5884dd206b` | MIT |
| `catputer-ref` | `m0rg0t/catputer` | `769a21555525b0b4717e0d25806eae23f82b0e1f` | 代码 MIT；资源 CC BY 4.0 (`LICENSE-ASSETS.md`) |

另已探测 `m5stack/M5Cardputer-UserDemo` 分支：`refs/heads/CardputerADV` (`9d7190317d49ff87fa98db345b049ed77c5a1780`) 与 `refs/heads/main` (`a897c5f2752003dba6d960b572f4c6ec8e71abea`) 均存在（未克隆）。

---

## 5. 框架决策与构建验证

- **框架决策**：**ESP-IDF v5.5.5 原生 C++**（详见 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)）。
- **最小工程构建验证**（`main/app_main.cpp` 仅打印 `pocket-radio-os boot`）：
  - 命令：`bash -c '. ~/esp/esp-idf-v5.5.5/export.sh >/dev/null 2>&1 && idf.py set-target esp32s3 && idf.py build && idf.py size'`
  - 结果：**成功**（`Project build complete`）
  - `pocket-radio-os.bin` 大小：`0x2e810` 字节（190,480 字节；`idf.py size` 总镜像 190,369 字节；DIRAM 已用 56,211 / 341,760 字节 = 16.45%，剩余 285,549 字节）
  - SHA256：
    - `build/pocket-radio-os.bin`: `e948db99c8cda3b3f94b1955b914cd3200b3eab2d440c5699746447df6f3e96f`
    - `build/bootloader/bootloader.bin`: `76321b3aaf6d4c0f6aeb2d1fee7ef7fa8f3511a513253ab7da54d9c8b93a231f`
    - `build/partition_table/partition-table.bin`: `7f00b6c042a89b15b0cac534f82ed988caf29278ff5700b0c511eb1b5bb7c820`

### 编译与烧录命令（分离）
- **仅编译**（可安全反复执行）：
  ```bash
  bash -c '. ~/esp/esp-idf-v5.5.5/export.sh >/dev/null && idf.py build'
  ```
- **烧录**（**需用户确认，且须先接好 Cardputer-ADV 串口并确认端口名，当前 `/dev/ttyACM0` 非 ESP32**）：
  ```bash
  bash -c '. ~/esp/esp-idf-v5.5.5/export.sh >/dev/null && idf.py -p /dev/ttyACM<X> flash'
  ```

### 恢复方案
1. 首次刷写新固件前（需用户明确确认并连接 Cardputer-ADV）：先读取芯片与 Flash 信息并备份完整 8MB 原固件：
   ```bash
   esptool --chip esp32s3 -p /dev/ttyACM<X> flash_id
   esptool --chip esp32s3 -p /dev/ttyACM<X> read_flash 0 0x800000 flash-backup-pocketradio.bin
   ```
2. 恢复时使用对应备份镜像回写（同样需确认串口与目标设备）：
   ```bash
   esptool --chip esp32s3 -p /dev/ttyACM<X> write_flash 0x0 flash-backup-pocketradio.bin
   ```

---

## 6. 阻塞与未解决问题

1. **Cardputer-ADV 未连接或未识别串口**：当前 `/dev/ttyACM0` 为 MediaTek Android 设备，无法实机读 Flash ID、备份原固件或进行阶段 1 实机测试。
2. **`ffmpeg` / `ffprobe` 缺失**：系统未安装 `ffmpeg` / `ffprobe`，阶段 2 环境音素材转码及阶段 4 网络电台流预检前需安装。
3. **硬件已有风险备忘**（来自 `<BASELINE_REPO>/AUDIO_TEST.md` 与 `FONT_METRICS.md`）：
   - ES8311 寄存器在 ESP32 软复位后保持状态，固件启动和音频停止时必须显式关断 codec 以防底噪。
   - M5Unified 0.2.23 在该机实测麦克风读数异常（固定 `-8`），阶段 3 录音需对照 `esp_codec_dev` 与 `M5Cardputer-UserDemo@CardputerADV` 排查。
   - `efontCN` 缺字（如 `語`）且占用 213–551 KB Flash，阶段 1 按 SPEC_V2 第 5 节采用 Noto Sans CJK SC 离线子集位图。
4. **未验证内容**：中国/日本候选电台直连流、环境音素材下载与试听、2GB microSD 卡实际 CID/CSD 与 FAT16 挂载均待后续阶段执行。

---

## 7. 阶段 1 下一步清单（历史规划，已由第 8 节推进）

1. 用户确认连接 Cardputer-ADV、确认读取芯片/备份原固件、确认是否安装 `ffmpeg`。
2. 设计 8MB `partitions.csv`、引入 `m5stack/m5gfx`、建立 `assets/i18n/zh_CN.json` 与离线中文字库生成脚本（含覆盖率校验）。
3. 实现 TCA8418 56 键诊断页面与统一 `KeyRouter` + `KeyBinding` 表（含 `H` 帮助页、全局音量、密码输入 `Fn` 例外与字符表）。
4. 实现 240×135 暖灰/琥珀 UI 框架（首页 5 项、快捷键帮助页、系统设置、Wi-Fi 本机扫描/连接、SD 卡检测/首次专用 2GB 卡初始化）。
5. 实机逐键验收、Wi-Fi 验收与 2GB microSD 初始化验收并记录到本文件。

---

## 8. 阶段 1：里程碑 A 进展（2026-12-08）

### 8.1 原机 8MB Flash 只读检查与完整备份（见 [docs/HARDWARE_BACKUP.md](docs/HARDWARE_BACKUP.md)）
- **目标设备**：`/dev/ttyACM0`（`ID_VENDOR_ID=303a`、`ID_MODEL_ID=1001`，`ID_SERIAL_SHORT=xx:xx:xx:xx:xx:xx`），`ESP32-S3 (QFN56) (revision v0.2)`，MAC `xx:xx:xx:xx:xx:xx`。
- **Flash 与安全状态**：GigaDevice (`c8` / `4017`) 8MB (`0x800000`) `quad` `3.3V`；`Secure Boot: Disabled`、`Flash Encryption: Disabled`（`SPI_BOOT_CRYPT_CNT: 0x0`、`Flags: 0x00000000`、`BLOCK_KEY0`–`5` 均为 `USER/EMPTY`）。
- **备份文件**（已加入 `.gitignore` 忽略，不入库）：
  - 路径：`backups/flash-backup-2026-12-08-pre-pocketradio.bin`
  - 大小：`8388608` 字节（8 MiB）
  - SHA256：`<LOCAL_BACKUP_SHA256>`
  - `esptool verify-flash`：`Verification successful (digest matched).`（通过）

### 8.2 主机工具补充
- **`ffmpeg` / `ffprobe`**：已安装 **ffmpeg 7.0.2-static**，可执行入口位于 `~/.local/bin/ffmpeg` 与 `~/.local/bin/ffprobe`（软链接至 `~/.local/opt/ffmpeg-7.0.2-amd64-static/`）。

### 8.3 中文字库与 i18n（见 [docs/FONT_REPORT.md](docs/FONT_REPORT.md)）
- 已建立 `assets/i18n/zh_CN.json` 与 `tools/i18n/gen_i18n.py` -> `main/ui/i18n_zh.h`（294 条字符串）。
- 已建立 `tools/fontgen/gen.sh` / `gen_font.py`，基于 `NotoSansSC-Regular.otf` 生成 `main/ui/font/zh_font_data.c`（S12: 3879 字形 / 190,076 B；S16: 3879 字形 / 292,744 B；S20: 446 字形 / 43,008 B；合计 Flash `.rodata` `525,828` 字节 = `513.50 KiB`）。
- 执行 `./tools/fontgen/gen.sh` 退出码 `0`，`Validation: PASS`（`i18n` 373 字符、`sd_payload` 50 字符 across S12/S16/S20 缺字数为 `0`）。

### 8.4 阶段 1 固件骨架与全量编译结果（见 [docs/STAGE1_FIRMWARE.md](docs/STAGE1_FIRMWARE.md)）
- 已实现板级初始化与 ES8311 关断、TCA8418 56 键驱动与键盘诊断页、唯一 `kKeyBindings[]` 路由表与 `H` 帮助页、240×135 暖灰/琥珀行条带 UI、5 项首页与占位页、Wi-Fi 扫描/连接/NVS 凭据与无密码日志保护、SD 卡 SDSPI 挂载（`format_if_mount_failed=false`）与二次确认专用卡初始化，以及 8MB `partitions.csv`（`factory` 6 MiB）。
- 编译命令：`bash -c '. ~/esp/esp-idf-v5.5.5/export.sh >/dev/null && idf.py build size'`（CMake 自动选用真实字库 `ui/font/zh_font.cpp` + `ui/font/zh_font_data.c`，未回退 stub）。
- 产物与内存统计：
  - `build/pocket-radio-os.bin` 大小：`0x17ba70`（`1,555,056` 字节；`idf.py size` 总镜像 `1,554,935` 字节）
  - `build/pocket-radio-os.bin` SHA256：`e7502bbc61f3e0eb71b72a464ee929eafbc458f1ee040855b3c5d8522f98be64`
  - `build/bootloader/bootloader.bin` SHA256：`ebd8ab9e700939472a7ad1e5165adad23f280ef40cbb9d0cb088f9edd11f818d`
  - `build/partition_table/partition-table.bin` SHA256：`fabcbebf733457e9706b46544b2a1cb9672a8e1ce626f5dc7d7e6fb4738d5b0e`
  - `app` 分区（`factory` `0x600000` = 6,291,456 字节）剩余空间：`0x484590` 字节（`4,736,400` 字节，剩余 `75%`）
  - DIRAM 占用：`121,627 / 341,760` 字节（`35.59%`，剩余 `220,133` 字节；`.text` `80,095`、`.data` `21,092`、`.bss` `20,440`）
  - IRAM 占用：`16,384 / 16,384` 字节（`100.0%`）；Flash Code `.text`：`739,548` 字节；Flash Data `.rodata` + `.appdesc`：`697,784` 字节

### 8.5 屏幕旋转根因修复与占位 UI 清理（2026-12-08）
- **根因**：`m5stack/m5gfx` `0.3.1` 将 `M5CardputerADV` 面板默认 `offset_rotation` 设为 `1`，原 `M5.Display.setRotation(1)` 导致屏幕顺时针偏转 90° 成 135×240 竖屏。
- **修复**：
  1. [main/board/board.cpp](main/board/board.cpp)：读取 `panel->config().offset_rotation & 3`，按 `(4 + 1 - off_rot) & 3` 自适应计算 `target_rot` 使 `(target_rot + off_rot) & 3 == 1`（正向 240×135 横屏），并在 `Board init` 日志输出 `rot` 与 `off_rot`。
  2. [main/ui/screens_placeholders.cpp](main/ui/screens_placeholders.cpp)：移除 `render_radio()` 右下角占位三角图标 `draw_play_triangle`；移除 `render_recorder()` 待机态灰点并将 `i18n::rec_ex_name` 左对齐至 `x=10`。
- **最新构建统计**（`idf.py build size`）：
  - `build/pocket-radio-os.bin` 大小：`0x17b6e0`（`1,554,144` 字节；`idf.py size` 总镜像 `1,554,027` 字节）
  - `build/pocket-radio-os.bin` SHA256：`7c1a244e3485cce9afb5cc675302f180d11fb3f4175d3888343db5377d9914dc`
  - `app` 分区剩余空间：`0x484920` 字节（`4,737,312` 字节，剩余 `75%`）
  - DIRAM 占用：`121,627 / 341,760` 字节（`35.59%`，剩余 `220,133` 字节）；Flash Code `.text`：`738,624` 字节；Flash Data：`697,800` 字节

### 8.6 USB 充电指示、串口维护命令与 2GB FAT16 实机初始化（2026-12-08）
- **固件增强**：
  1. [main/CMakeLists.txt](main/CMakeLists.txt)、[main/board/board.h](main/board/board.h)、[main/board/board.cpp](main/board/board.cpp)：接入 `esp_driver_usb_serial_jtag`，在 `board::init()` 安装 USB-Serial-JTAG 驱动（RX/TX 1024 B）并启用 `usb_serial_jtag_vfs_use_driver()`，`BatteryInfo` 新增 `usb_connected`（经 `usb_serial_jtag_is_connected()` 探测）。
  2. [main/ui/theme.h](main/ui/theme.h)、[main/ui/ui_manager.cpp](main/ui/ui_manager.cpp)、[main/ui/screens_settings.cpp](main/ui/screens_settings.cpp)：新增 `CHG_GREEN`（`#78C272`）；右上角电池在 `is_charging || usb_connected` 时切换柔和绿并绘制内部几何充电闪电标记；键盘诊断页与“关于”页实时显示电量及 `i18n::charging`（无新增硬编码 UI 字符串）。
  3. [main/storage/sd_manager.cpp](main/storage/sd_manager.cpp)：在 `initialize_dedicated_card()` 中补充写出 `/sd/pocketradio/licenses/credits.txt`（内容与 `sd_payload/pocketradio/licenses/credits.txt` 一致），并在 `refresh_space()` 后立即调用 `reload_content()`。
  4. [main/app_main.cpp](main/app_main.cpp)：主循环非阻塞解析串口维护命令（`pr_status` / `pr_sd_info` / `pr_sd_ls` / `pr_sd_check` / `pr_sd_format_dedicated_2gb` / `pr_reboot`），其中 `pr_sd_format_dedicated_2gb` 强制校验 `1500000000 <= phys_bytes <= 2300000000` 才执行。
- **SD 打包校验工具**：
  - 新增 [tools/pack_sd.py](tools/pack_sd.py)（纯 Python 3 标准库），校验 `sd_payload/pocketradio/` 下全部 JSON（UTF-8 无 BOM、`version == 1`、安全相对路径），并支持 `--dest` 增量复制模板（不格式化磁盘）；已运行生成 [tools/sd_payload_manifest.json](tools/sd_payload_manifest.json)（共 6 个文件，退出码 0）。
- **编译与增量刷写**（保留 `0x9000` NVS Wi-Fi 凭据，未执行 `erase-flash`）：
  - `build/pocket-radio-os.bin` 大小：`0x17e160`（`1,565,024` 字节；`idf.py size` 总镜像 `1,564,911` 字节），`app` 分区剩余 `0x481ea0` 字节（`75%`）
  - `build/pocket-radio-os.bin` SHA256：`b461f159d6f0acbe9e3c46ff1359c988bdc7e6583a22f0b3d09ca017f6b1a3aa`
  - DIRAM 占用：`125,347 / 341,760` 字节（`36.68%`，剩余 `216,413` 字节）；Flash Code `.text`：`741,732` 字节；Flash Data：`701,984` 字节
- **实机串口与 2GB SD 卡格式化验收结果**（`/dev/ttyACM0`，`303a:1001` / `xx:xx:xx:xx:xx:xx`）：
  - 格式化前：`@STATUS display=240x135 rot=0 usb=1 bat_mv=4028 bat_pct=91 wifi=3 sd=1`；`@SD_INFO status=1 detected=1 sdhc=0 cid=00000 phys_bytes=1966080000 fs_type=3`（原 FAT32，含旧文件）。
  - 执行 `pr_sd_format_dedicated_2gb`：`@SD_FORMAT_DONE ok=1 fs_type=2 phys=1966080000 total=1965785088 used=458752 free=1965326336 stations=7 ambient=9 presets=2`（**FAT16 格式化成功**）；`pr_sd_ls` 核实 `/sd/pocketradio/` 下 7 个目录及全部 6 个默认文件（`stations.json` 808 B、`favorites.json` 53 B、`library.json` 799 B、`presets.json` 348 B、`settings.json` 265 B、`credits.txt` 1232 B）字节数与 `sd_payload_manifest.json` 完全一致。
  - 执行 `pr_reboot` 重启 5 秒后复测：
    - `Board init: board=24 rot=0 off_rot=1 display=240x135 imu=1(6)`、`TCA8418 initialized at 0x34`、`Mounted 00000 (SDSC), phys=1966080000 B, fs=2`
    - `@STATUS display=240x135 rot=0 usb=1 bat_mv=4028 bat_pct=91 wifi=3 sd=1 heap_free=194336 heap_largest=151552 heap_min=189104`（NVS Wi-Fi 凭据完整保留并自动重连 `wifi=3`）
    - `@SD_INFO status=1 detected=1 sdhc=0 cid=00000 phys_bytes=1966080000 fs_type=2 total=1965785088 used=458752 free=1965326336`
    - `@SD_CHECK ok=1 rw_ok=1 dirs=7 files=6 wavs=0 jsons=5`

### 8.7 未完成项（阶段 1 转入阶段 2 跟踪）
1. **阶段 1 人工实机交互验收**：在设备上肉眼确认横向屏幕 UI、USB 绿色充电图标与电量显示、TCA8418 56 键逐键诊断及物理按键操作。

---

## 9. 阶段 2：统一音频引擎与环境声音（2026-12-09）

### 9.1 阶段 2 架构与实现
1. **统一 `AudioEngine`（[main/audio/audio_engine.h](main/audio/audio_engine.h)、[main/audio/audio_engine.cpp](main/audio/audio_engine.cpp)）**：
   - 仅使用新版 `driver/i2s_std.h`（`esp_driver_i2s`），严禁混用旧版 `driver/i2s.h`；引脚 `BCLK=GPIO_NUM_41`、`WS=GPIO_NUM_43`、`DOUT=GPIO_NUM_42`、`DIN/MCLK=I2S_GPIO_UNUSED`，16-bit Philips 立体声（单声道复制左右声道），`dma_desc_num=8`、`dma_frame_num=256`、`auto_clear=true`。
   - 独立 FreeRTOS 任务（优先级 `6`、栈 `6144` B，记录 `stack_hwm`），通过队列投递命令与互斥快照读取状态；启动时按序配置 ES8311 (`0x18`)，停止/报错时写出 >=20ms 静音帧等待 DMA 排空并删除 I2S 通道，调用 `board::codec_off()` 消除待机底噪；内置 4 次方感知音量曲线、`gain_q15`、`sleep_fade_q15` 与 ~20ms 软件淡入淡出。
   - 对共享 `M5.In_I2C`（TCA8418 / BMI270 / ES8311）在 `board::i2c_lock()`/`i2c_unlock()` 下加锁保护。
2. **WAV 流式循环与三种算法噪音（[main/ambient/](main/ambient/)）**：
   - `wav_source.h/.cpp`：流式解析 RIFF/WAVE（跳过 `JUNK`/`LIST` 等非 `fmt `/`data` 块，支持 16-bit 单/立体声下混，8000–48000 Hz 按需调 `i2s_channel_reconfig_std_clock`），每次 256 帧小块读取，尾端 `192` 帧与头端平滑交叉淡化。
   - `noise_generator.h/.cpp`：16 kHz 实时生成（确定性 `xorshift32` PRNG、滤波器状态跨块保留、10 Hz 一阶去 DC 高通 + `tanh` 软限幅）：`white_noise`、`pink_noise`（Paul Kellet 7 极点 1/f）、`brown_noise`（泄漏积分器）。
   - `ambient_library.h/.cpp`：解析 `/sd/pocketradio/ambient/library.json` 并自动发现同目录额外 `.wav`（不改用户文件）；无卡时回退内置 9 项（ID 7–9 三种噪音无卡始终可用）。
3. **电源、睡眠定时与延迟原子保存（[main/power/power_manager.h](main/power/power_manager.h)、[main/power/power_manager.cpp](main/power/power_manager.cpp)）**：
   - 60s 调暗 → 120s 熄屏（不中断播放），BMI270 拿起唤醒增加重力幅度窗口 `[0.85g, 1.18g]` + 夹角 ~14° + 播放态连续 3 次采样防扬声器微振误触。
   - 基于 `esp_timer_get_time()` 的独立单调睡眠定时器，末段 `fade_out_sec` 平滑降 `sleep_fade_q15` 至 0 后 `AudioEngine::stop()`；支持 `WIFI_PS_MIN_MODEM` 省电与 `offline_wifi` 开关。
   - 音量/亮度/定时/熄屏/拿起亮屏等配置修改后延迟 5 秒合并原子写入 `/sd/pocketradio/config/settings.json`（`.tmp` → `fsync` → `.bak` → `rename`），主文件损坏时自动从 `.bak` 恢复。
4. **环境声音 UI 与串口工具**：
   - [main/ui/screens_ambient.cpp](main/ui/screens_ambient.cpp)（替换占位页）：支持播放页与 5 行分页列表页切换、7 种几何线条图标、可用性/缺卡/缺文件提示、1–9 直切、左右切歌、全局空格暂停/继续、`-`/`=` 调音量、首页 `02 环境声音` 动态显示“播放中”。
   - [main/app_main.cpp](main/app_main.cpp) 新增 `pr_audio_play` / `pr_audio_pause` / `pr_audio_stop` / `pr_audio_status` 与安全分块上传 `pr_put_begin` / `pr_put_b64` / `pr_put_end`；新增 [tools/upload_sd_serial.py](tools/upload_sd_serial.py)（512B 块 base64 + `@PUT_ACK` + CRC32 校验）。

### 9.2 6 段 CC0 环境音素材摘要（见 [docs/AMBIENT_ASSETS.md](docs/AMBIENT_ASSETS.md)）
由 `tools/fetch_ambient_assets.py` 下载并校验原哈希，经 `~/.local/bin/ffmpeg` 转为 `16000 Hz / 16-bit / mono pcm_s16le` 并通过 `ffprobe` 与 `tools/pack_sd.py`（12 个文件，生成 [tools/sd_payload_manifest.json](tools/sd_payload_manifest.json)）校验；`.wav` 已加入 `.gitignore` 不入库：
- `01_rain.wav`（夜晚雨声）：1,246,444 B / 38.950s / 真实录音 / SHA256 `ce04f399dccf228c47077241fb28e64897c1287be5814be335c24e6a61be6daa`
- `02_fire.wav`（柴火燃烧）：766,444 B / 23.950s / 程序合成 / SHA256 `2d9c531f2d4d9a35b0875d355854c71e308bba4e877ef43032e777aa09d58b29`
- `03_ocean.wav`（海浪）：766,444 B / 23.950s / 程序合成 / SHA256 `c0c61b2c5b39ef165e0937abc060e68ba8b0953882a784497248768e1d836f1c`
- `04_train.wav`（夜间列车）：1,120,090 B / 35.001s / 真实录音 / SHA256 `8241e915776c49782e7d9a19467a9faffc59d32f729a9ec16aaf7a3be6064174`
- `05_forest.wav`（森林）：1,920,044 B / 60.000s / 真实录音 / SHA256 `1e51a4fd5364048d4f80f73e771c37c6827e8814f220fed3042dd645af744cac`
- `06_fan.wav`（风扇）：1,834,220 B / 57.318s / 真实录音 / SHA256 `2d41f4f5441b1ba99baf46f516325cc1a2a0a642cae778d82d30f6965dca9bb4`

### 9.3 验证与编译结果
- **字库与 i18n**：`python3 tools/i18n/gen_i18n.py`（299 条字符串）→ `./tools/fontgen/gen.sh` 退出码 `0`，`Validation: PASS`（0 缺字，S12/S16/S20 共 `525,798` B）。
- **宿主单元测试**（[tests/test_stage2_host.cpp](tests/test_stage2_host.cpp)，`g++ -std=c++17 -Wall -Wextra -Werror`）：全部通过（`ALL STAGE 2 HOST UNIT TESTS PASSED!`），覆盖 `JUNK`/`LIST` 跳过、立体声下混、循环交叉淡化连续性、全部 6 个真实 CC0 WAV 文件，以及 60s 白/粉/棕噪音（`white mean=-0.01 rms=7167.98`、`pink mean=-0.48 rms=5111.84`、`brown mean=-0.01 rms=3455.96`）。
- **ESP-IDF 编译**（`idf.py build size`，退出码 0）：
  - `build/pocket-radio-os.bin` 大小：`0x18af60`（`1,617,760` 字节；`idf.py size` 总镜像 `1,617,651` 字节），`app` 分区剩余 `0x4750a0` 字节（`74%`）
  - `build/pocket-radio-os.bin` SHA256：`253448bebf94588904a78192b2edec94254d2b5b8ab68fd5d39045f702fe53c1`
  - DIRAM 占用：`130,879 / 341,760` 字节（`38.30%`，剩余 `210,881` 字节；`.text` `84,275`、`.bss` `25,320`、`.data` `21,284`）
  - IRAM 占用：`16,384 / 16,384` 字节（`100.0%`）；Flash Code `.text`：`782,704` 字节；Flash Data：`712,972` 字节

### 9.4 实机增量刷写、6 段 CC0 WAV 上传与串口音频冒烟验收（2026-12-09）
- **固件刷写与启动**：
  - 核验设备 `ID_VENDOR_ID=303a`、`ID_MODEL_ID=1001`、`ID_SERIAL_SHORT=xx:xx:xx:xx:xx:xx`，通过 `idf.py -p /dev/ttyACM0 flash` 增量刷写（未执行 `erase-flash`，未格式化 SD 卡）。
  - 实际写入校验的 `build/pocket-radio-os.bin`（`1,617,760` B，commit `88b19cc`）：SHA256 `7b477c92d4ce6e24b263325d87144c9207f108fb728779771e3a21d372812620`。
  - 经 `esptool --after watchdog-reset read-mac` 退出下载模式后顺利进入应用（设备重新枚举为 `/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_xx:xx:xx:xx:xx:xx-if00`）。
- **串口分块上传（[tools/upload_sd_serial.py](tools/upload_sd_serial.py) 改用 `readline()` + 256/384B 块与 CRC32 校验）**：
  - `licenses/credits.txt`：`5,083` B / CRC32 `9b9bbe99`
  - `ambient/01_rain.wav`：`1,246,444` B / CRC32 `dbe68c62`
  - `ambient/02_fire.wav`：`766,444` B / CRC32 `9dd60da9`
  - `ambient/03_ocean.wav`：`766,444` B / CRC32 `2ee09288`
  - `ambient/04_train.wav`：`1,120,090` B / CRC32 `2daa1c61`
  - `ambient/05_forest.wav`：`1,920,044` B / CRC32 `cff4c9da`
  - `ambient/06_fan.wav`：`1,834,220` B / CRC32 `e8325923`
- **`pr_reboot` 重启后实测数据**：
  - 启动日志：`Board init: board=24 rot=0 off_rot=1 display=240x135 imu=1(6)`、`TCA8418 initialized at 0x34`、`Mounted 00000 (SDSC), phys=1966080000 B, fs=2`、`Ambient library loaded: 9 items`。
  - `pr_sd_check`：`@SD_CHECK ok=1 rw_ok=1 dirs=7 files=12 wavs=6 jsons=5`（`pr_sd_ls` 核实全部 12 个文件与大小完整）。
  - `pr_status`（Wi-Fi 自动重连 `<LAN_IP>` 后）：`@STATUS display=240x135 rot=0 usb=1 bat_mv=4164 bat_pct=100 wifi=3 sd=1 heap_free=179420 heap_largest=126976 heap_min=164476`（NVS Wi-Fi 凭据完整保留）。
  - `pr_audio_play 7`（白噪音，2s+ 后）：`@AUDIO_STATUS state=3 id=7 rate=16000 vol=15 underrun=0 elapsed_ms=2973 stack_hwm=3072 heap_free=167944 heap_largest=126976`。
  - `pr_audio_play 1`（`01_rain.wav`，3s+ 后）：`@AUDIO_STATUS state=3 id=1 rate=16000 vol=15 underrun=0 elapsed_ms=3886 stack_hwm=1952 heap_free=170104 heap_largest=126976`。
  - `pr_audio_stop` 后：`@AUDIO_STATUS state=0 id=0 rate=16000 vol=15 underrun=0 elapsed_ms=5022 stack_hwm=1952 heap_free=179420 heap_largest=126976`（干净返回 `IDLE` 且内部堆恢复 `179,420` B）。

### 9.5 环境音无声根因修复与重新编译（2026-12-09）
- **根因**：
  1. 开机 `board::codec_off()` 将 ES8311 设为 `0x31=0x60`（硬件 DAC 软静音）与 `0x0E=0x6A`（调制器掉电），原 `codec_on_es8311()` 未清除 `0x31`/`0x0E` 且缺少时钟/SDP 格式（`0x09=0x0C` / `0x0A=0x0C`）与内部上电序列，导致有 I2S 数据流却无声音输出。
  2. 原四次方音量曲线在 15% 默认音量时衰减过深（`0.15^4 ≈ 0.0005`），改用二次方曲线 `norm * norm`。
  3. 环境音播放页在待机态按 `OK` 原先仅切入列表页，现改为未激活时按 `OK` 立即开播当前选中曲目。
- **修复内容**：
  1. [main/audio/audio_engine.cpp](main/audio/audio_engine.cpp)：重构 `codec_on_es8311(uint32_t sample_rate)`，按 Espressif 官方 `es8311.c` 完整配置时钟、OSR、16-bit I2S（`0x09=0x0C`、`0x0A=0x0C`）、`0x0E=0x02`、`0x31=0x00`、`0x32=0xBF`，写入后回读 `0x00/0x09/0x0D/0x0E/0x12/0x13/0x31/0x32` 打印日志确认；音量曲线改为 `norm * norm`。
  2. [main/ui/screens_ambient.cpp](main/ui/screens_ambient.cpp)：播放页按 `Confirm`（`OK`）时若当前项未处于播放/暂停激活状态则直接调用 `start_ambient_item()` 开播，已激活时切至列表页。
  3. [main/app_main.cpp](main/app_main.cpp)：新增只读串口诊断命令 `pr_codec_regs` 打印 ES8311 关键寄存器。
- **验证与编译结果**（本轮按要求未刷写 `/dev/ttyACM0`）：
  - 宿主单元测试（[tests/test_stage2_host.cpp](tests/test_stage2_host.cpp)）：`ALL STAGE 2 HOST UNIT TESTS PASSED!`（含 6 段 CC0 WAV 与 60s 白/粉/棕噪音）。
  - `idf.py build size`（退出码 0）：`build/pocket-radio-os.bin` 大小 `0x18b280`（`1,618,560` 字节；`idf.py size` 总镜像 `1,618,451` 字节），`app` 分区剩余 `0x474d80` 字节（`74%`），DIRAM `130,879 / 341,760` 字节（`38.30%`），Flash Code `.text` `783,264` B，Flash Data `713,212` B。
  - `build/pocket-radio-os.bin` SHA256：`ef49f9076289036288adaacf2ef4a7ba2fb1760e3e53529d500e6cca1a131b02`。

### 9.6 ES8311 解静音修复真机刷写与 `pr_codec_regs` 实测验证（2026-12-09）
- **刷写记录**（保留 NVS Wi-Fi 与 SD 卡已有 WAV，未执行 `erase-flash`）：
  - 刷写前校验 `build/pocket-radio-os.bin` SHA256 为 `ef49f9076289036288adaacf2ef4a7ba2fb1760e3e53529d500e6cca1a131b02`；执行 `idf.py -p /dev/ttyACM0 flash`（版本 `6a65fca` 重编 `esp_app_desc`，实际写入并校验 `1,618,560` B，SHA256 `4b9ed3b29ab9e8e1e2507c29d62a84e5b44e562bb164a2bd4ab6a9ee514f1ead`）。
- **串口实测原始输出（`/dev/ttyACM0`, `115200`）**：
  - 启动状态（`pr_status`）：`@STATUS display=240x135 rot=0 usb=1 bat_mv=4090 bat_pct=98 wifi=3 sd=1 heap_free=179464 heap_largest=135168 heap_min=173864`
  - 待机态寄存器（`pr_codec_regs`）：`@CODEC_REGS 00=00 01=B5 02=18 09=00 0D=FC 0E=6A 12=02 13=00 31=60 32=00 37=08`（确认 `31=60` 硬件静音、`0E=6A` 调制器掉电）
  - 开播 `01_rain.wav`（`pr_audio_play 1`，注：当前固件未实现 `pr_audio_vol` 命令，故沿用 SD 卡配置 `vol=100`）：
    - `I (24887) audio_eng: ES8311 on: r00=80 r09=0C r0D=01 r0E=02 r12=00 r13=10 r31=00 r32=BF`
    - 播放态 `pr_codec_regs`：`@CODEC_REGS 00=80 01=BF 02=18 09=0C 0D=01 0E=02 12=00 13=10 31=00 32=BF 37=08`（全部关键寄存器 `09=0C`、`0E=02`、`12=00`、`13=10`、`31=00`、`32=BF` 完全符合预期）
    - 播放态 `pr_audio_status`：`@AUDIO_STATUS state=3 id=1 rate=16000 vol=100 underrun=0 elapsed_ms=4435 stack_hwm=1952 heap_free=170116 heap_largest=129024`
  - 停止播放后（`pr_audio_stop`）：
    - 停机态 `pr_codec_regs`：`@CODEC_REGS 00=00 01=BF 02=18 09=0C 0D=FC 0E=6A 12=02 13=00 31=60 32=00 37=08`（`board::codec_off()` 生效：`31=60`、`0E=6A`、`00=00`、`32=00`）
    - 停机态 `pr_audio_status`：`@AUDIO_STATUS state=0 id=0 rate=16000 vol=100 underrun=0 elapsed_ms=5475 stack_hwm=1952 heap_free=179444 heap_largest=135168`（回到 `state=0` 且堆空间恢复 `179,444` B）

### 9.7 阶段 2 真机听感确认与云端交接审计打包（2026-12-09）
- **真机听感确认**：用户已在实际硬件上验收环境音外放，确认声音恢复正常、可正常使用。
- **云端交接审计**：
  - 新增全仓审计与云端 Agent 接力手册：[docs/CLOUD_HANDOFF_AUDIT.md](docs/CLOUD_HANDOFF_AUDIT.md) 与根目录入口 [README.md](README.md)。
  - 完成安全与敏感信息扫描：`main/`、`docs/`、`tools/`、`sd_payload/` 与 Git 提交历史中无 Wi-Fi 密码、Token 或密钥；8MB 原始 Flash 备份留在本地 `backups/` 且不打包上传。
- **待云端 Agent 接力开发项（Stage 3–6）**：
  1. **Stage 3**：录音机（ES8311 + I2S RX 流式 WAV 录制、回放与 `.tmp` 断电恢复，替换 `screens_placeholders.cpp`）。
  2. **Stage 4**：网络电台（HTTPS TLS 证书校验、ICY metadata、`minimp3` 解码与 Radio Browser 真实可用电台验证）。
  3. **Stage 5**：声音合成（16kHz 块级定点混音器与 `presets.json` 原子保存）。
  4. **Stage 6**：五功能 50 次切换稳定性压测、功耗记录与最终验收。

---

## 10. 阶段 3（录音机）与 Stage 1–3 联合审计整改（2026-12-09 · 云端沙箱离线完成，待回传真机实测）

> **声明**：本阶段开发、联合审计、宿主回归测试与固件编译均在 Google 云端隔离沙箱（无本地 USB/串口）完成；**未执行任何实体 Cardputer-ADV 刷机或真机运行测试**，所有硬件实测项均明确标记为 **「待回传真机实测」**。

### 10.1 Stage 3 录音机实现（检查点 Commit `784f934`）
1. **流式 WAV 录制与断电恢复（`main/audio/wav_recorder.h/.cpp`）**：
   - 标准 44 字节 RIFF/WAVE 头构建与回填；无锁单生产/单消费 `PcmRingBuffer`（16 KiB，仅录音时按需分配，停止即释放）；
   - `WavRecorderWriter` 写入 `/sd/pocketradio/recordings/REC_XXXXXX.tmp`，每 5 秒同步 WAV 头并 `fsync`，停止时原子重命名为 `.wav`；剩余空间 `<10 MiB` 自动保护停录；开机扫描遗留 `.tmp` 并经 `.rec` 校验拷贝后自动恢复为可播放 `.wav`。
2. **统一 `AudioEngine` I2S RX 与 ES8311 ADC 采集（`main/audio/audio_engine.h/.cpp`、`main/ambient/wav_source.h/.cpp`）**：
   - 单一所有者独占 `I2S_NUM_0`，录音与播放严格互斥；遵循无 MCLK 铁律（先启 I2S RX BCLK，延迟 35ms 再写 `SYSTEM(0x0D)=0x01`）；专用 `rec_writer_task`（栈 `4096` B）后台写盘；`wav_source` 扩展 `loop=false` 支持录音单次回放。
3. **录音机 UI 与串口命令（`main/ui/screens_recorder.cpp`、`main/app_main.cpp`）**：
   - 替换 `screens_placeholders.cpp` 占位页，支持实时电平/波形、暂停/恢复、录音列表回放与二次确认删除；新增 `pr_rec_start`、`pr_rec_pause`、`pr_rec_resume`、`pr_rec_stop`、`pr_rec_status`、`pr_rec_list`、`pr_rec_play`、`pr_rec_del` 诊断命令。

### 10.2 Stage 1–3 联合审计与问题整改（代码 Commit `6fa4da2`）
1. **已知问题 001（环境音选曲与播放页显示不一致）**：
   - 根因：单索引 `s_sel_idx` 混用、全局 `Space` 优先级冲突、非原子 dirty flag 并发丢刷新、引擎未区分请求曲目与权威播放曲目。
   - 修复：新增 `main/ambient/ambient_state_logic.h`；`AudioEngine` 引入 `requested_ambient_id` / `ambient_req_seq` / `Buffering` 及连续切歌命令合并，失败清零 `active_ambient_id`；`screens_ambient.cpp` 与 `ui_manager.cpp` 严格以引擎状态为权威数据源并统一 `Space`/`OK`/返回行为。
2. **已知需求 002（独立「电池与电源」详情页）**：
   - 新增 `main/board/battery_logic.h` 与 `main/ui/screens_battery.cpp`，在「系统设置」第 3 项（索引 2、快捷键 `3`）提供大字体百分比、电量图形、电压（mV）、独立充电状态（Cardputer-ADV `pmic_adc` 硬件不支持测充电状态，明确显示「未知(硬件不支持)」）、独立 USB 连接状态与估算值说明；仅亮屏且非帮助页时每 `1.5s` 局部刷新，熄屏零唤醒；读取异常显「未知」不显 `0%`。
3. **其余联合审计修复（详见 `STAGE1_3_AUDIT_REPORT.md` 与 `STAGE3_FIX_REPORT.md`）**：
   - **P0（3/3）**：`ui_manager.cpp` 原子 dirty flag 消费在绘制前（P0-01）；`sd_manager.cpp`/`app_main.cpp` 卸载或上传前调用 `AudioEngine::stop_and_wait_idle(3000)` 含自任务防死锁保护（P0-02）；`ambient_library.cpp` 加互斥锁与按值拷贝（P0-03）。
   - **P1（5/5）**：含 001/002、状态栏局部刷新保留标题（P1-03）、Wi-Fi 临时密码锁内拷贝并擦除（P1-04）、Space 键优先级对齐（P1-05）。
   - **P2（2/3）**：SD 空间刷新/卸载互斥（P2-02）；关闭拿起亮屏时跳过 BMI270 I2C 轮询（P2-03）。

### 10.3 离线验证与构建结果（Commit `6fa4da2`，ESP-IDF v5.5.3）
- **字库与 i18n**：323 条字符串，`gen_i18n.py` + `gen.sh` 通过（`0` 缺字，S12/S16/S20 共 `527,580` B）。
- **宿主单元测试（`-std=c++17 -Wall -Wextra -Werror -O2`）**：
  - `tests/test_stage2_host.cpp`：**PASS**
  - `tests/test_stage3_host.cpp`：**PASS**（WAV 头、流式写盘与断电 `.tmp` 恢复 4 场景）
  - `tests/test_audit_regressions_host.cpp`：**PASS**（6/6，覆盖环境音切歌/失败/重进、电池解耦与原子刷新）
- **固件编译与资源（`idf.py build size`，干净无 `-dirty`）**：
  - `build/pocket-radio-os.bin`：`1,632,944` B（`0x18eab0`，`app` 分区剩余 `74%`），SHA256：`2f7124901a6f925bf042b6fd77fec58096e3059e612f08f74b51c024ebeedc7e`
  - `build/bootloader/bootloader.bin`：`20,832` B，SHA256：`cdd684f467899943b9b211f3b423a1d178a87eede688b0ac08c95d1eb5b2c7f1`
  - `build/partition_table/partition-table.bin`：`3,072` B，SHA256：`fabcbebf733457e9706b46544b2a1cb9672a8e1ce626f5dc7d7e6fb4738d5b0e`
  - 静态 DIRAM：`132,311 / 341,760` B（`38.71%`，剩余 `209,449` B，较 Stage 2 仅 `+1,432` B）；IRAM：`16,384 / 16,384` B（`100.0%`）；Flash Code：`.text` `795,856` B；Flash Data：`715,348` B。

### 10.4 本机刷写后待验证步骤（待回传真机实测）
> 需在 **GPT-6.2 独立复审通过且用户明确授权** 后，于本地 Linux 电脑执行增量刷写（严禁 `erase-flash`）：
1. **串口基础回归**：运行 `pr_status` 与 `pr_sd_check`，确认 Wi-Fi 自动重连、SD 卡与 NVS 凭据完整。
2. **环境音一致性验证（001）**：在环境音列表中连选第 2/3/7 项用 `OK` 与 `Space` 播放、快速切歌、列表返回、暂停/恢复与重进页面，确认播放页标题与实际声音严格一致。
3. **电池详情页验证（002）**：进入 `系统设置 -> 电池与电源`（快捷键 `3`），核对大字体百分比、图形、电压 mV、充电「未知(硬件不支持)」、独立 USB 状态、估算说明、1.5s 局部刷新无闪烁及熄屏不唤醒。
4. **录音机 `pr_rec_*` 实测**：
   - `pr_rec_start` → 对麦克风说话 5–10 秒 → 观察 `pr_rec_status` 电平与波形 → `pr_rec_pause` / `pr_rec_resume` → `pr_rec_stop`；
   - `pr_rec_list` 确认生成 `REC_XXXXXX.wav` → `pr_rec_play 0` 试听外放清晰度 → 测试 UI 二次确认删除；
   - 录音中途硬复位/断电重启，验证开机 `.tmp` 自动恢复为可播放 `.wav`；
   - 记录录音中/停录后的 `pr_audio_status`、`pr_codec_regs` 与 `pr_status`（核对 `heap_free`、`heap_largest`、`stack_hwm`）。

---

## Stage 4 – Stage 6 云端全功能开发、虚拟设备测试与最终联合审计（2026-12-09）

- **开发分支**：`feat/stage4-6-cloud-dev`（基于注释基线标签 `stage3-audited-baseline` / `d4780dc`）
- **基线保护**：完整保留 `stage3_rollback/`（`bootloader.bin` / `partition-table.bin` / `pocket-radio-os.bin`）及回滚命令 `./tools/local_flash_and_backup.sh --rollback-stage3`。
- **Stage 4（网络电台）**：
  - 引入 CC0 `minimp3`（`main/third_party/minimp3/minimp3.h`），实现 `main/radio/station_store.*`、`main/radio/icy_mp3_decoder.*`、`main/ui/screens_radio.cpp`、`AudioEngine::SourceKind::Radio`（`esp_http_client` + `esp_crt_bundle_attach`、`16 KiB` 按需有界环形缓冲、最多 3 次重连、动态 I2S 采样率）及 `pr_radio_*` 串口 CLI。
  - 修复并闭环真实流式解码缺陷 `AUDIT-S4-01`（非 EOF 保持 `>= 2048 B` 同步前瞻，EOF `flush=true` 降至 `>= 128 B`），修复后本地 `/normal` 与 `/icy` 均恢复 78 帧、0 跳帧、2.038 s 精确时长；公网实流 SomaFM Groove Salad（ID 12）实测解码 115 帧（3.004 s，0 硬削波）。
- **Stage 5（声音合成器）**：
  - 实现 `main/synth/preset_store.*`、`main/synth/synth_engine.*`（16 kHz Q15 定点 3 轨混音、无爆音增益平滑、双曲软限幅）、`main/ui/screens_synth.cpp`（退役 `screens_placeholders.cpp`）及 `pr_synth_*` 串口 CLI。
  - 3 项合成器声学 WAV 实测 `hard_clip_runs = 0`；自定义预设原子保存（ID >= 3）且严格保护默认预设 1–2。
- **Stage 6（系统集成、虚拟设备测试与最终固件核算）**：
  - `assets/i18n/zh_CN.json` 共 341 条文案，重新生成字库 **0 缺字**（`529,800 B` Flash）。
  - Linux Native Virtual Cardputer-ADV (`sim/run_cloud_suite.py`) **18 PASS / 0 FAIL**（含 8 张真实字库 240×135 PNG 截图、6 段声学 WAV、9 项 HTTP 故障矩阵、60 次跨模式切换压测）；历史 `test_stage2_host` / `test_stage3_host` / `test_audit_regressions_host` 全部 PASS。
  - 最终 ESP32-S3 固件（ESP-IDF v5.5.3，`idf.py build size`）：
    - `bootloader.bin` (`0x0`): `20,832 B` (`cdd684f467899943b9b211f3b423a1d178a87eede688b0ac08c95d1eb5b2c7f1`)
    - `partition-table.bin` (`0x8000`): `3,072 B` (`fabcbebf733457e9706b46544b2a1cb9672a8e1ce626f5dc7d7e6fb4738d5b0e`)
    - `pocket-radio-os.bin` (`0x10000`): `2,038,768 B` (`68%` app 分区空闲，`e667b7aab9e2a6cfc19540893625a0076b89e0b24f5d8583177644f6783d6520`)
    - DIRAM：`144,223 / 341,760 B`（`42.2%`，剩余 `197,537 B`）；IRAM：`16,384 / 16,384 B`（`100.0%`）。
- **验证边界声明**：本阶段全部结果属于 `SOURCE_REVIEW` / `BUILD_PASS` / `HOST_TEST_PASS` / `EMULATOR_PASS` / `MOCK_TEST_PASS`，**实体硬件验收仍为 `HARDWARE_PENDING`**，请按 `LOCAL_AGENT_HANDOFF.md` 在实体 M5Stack Cardputer-ADV 上完成刷写与实测。
- **状态**：`CLOUD DEVELOPMENT COMPLETE — INDEPENDENT REVIEW AND HARDWARE VALIDATION PENDING`

---

## GPT-6.2 独立复审整改（Release Candidate 1 · 2026-12-09）

- **整改内容（零新增功能，专注稳定性与测试真实性）**：
  - **P0-01**：新增 `main/audio/session_lifecycle.h`，实现按次堆分配引用计数的 `RadioSession` 与 `SessionZombieGuard`，消除 `stop_radio_pipeline()` 超时后释放/复用共享缓冲及跨会话标志冲突风险；超时后进入安全 `AudioState::Error` 并阻止新会话启动，直到旧任务确认退出。
  - **P0-02**：实现独立引用计数的 `RecorderSession` 与 `WavRecorderWriter::close_preserve_tmp()`；`stop_and_finalize_recording()` 严格确认 `rec_writer_task` 退出后才排空/finalize，超时绝不并发操作缓冲或文件句柄，完整保留 `.tmp` 供开机恢复。
  - **P1-01**：在 `RadioReconnectPolicy` 中实现 `30 s + 32 KiB` 稳定播放窗口、连续 3 次重连上限与单会话 8 次总重连硬上限，防止短连接断流触发无限重连。
  - **P1-02 / P2-01**：新增多线程故障注入与持续压测套件 `tests/test_rc1_lifecycle_host.cpp`，全量套件在 **ASan + UBSan + LSan**（0 泄漏/0 UAF/0 UB）及 **ThreadSanitizer**（0 数据竞争）下 **24 PASS / 0 FAIL**；移除 `sim/run_cloud_suite.py` 中硬编码 `<OLD_BUILD_PATH>` 路径，更正验证标签为 `HOST_TEST_PASS` / `MOCK_TEST_PASS`。
  - **P1-03**：加固 `tools/local_flash_and_backup.sh`（多串口拦截、ESP32-S3/8MB 校验、SHA-256 自动核对、默认 8MB `chmod 600` 备份、分区表兼容检测与默认 App-only 更新、安全 `--sync-sd`）与 `tools/local_hw_verify.py`（响应解析、PASS/FAIL/SKIP、失败返回非零退出码）。
- **RC1 最终固件（ESP-IDF v5.5.3）**：
  - `pocket-radio-os.bin`：`2,041,664 B`（68% app 分区空闲，SHA-256 `c2bbc66bbcec0005d68af798d313f20b170ac13ca0667864770616510db25c45`）
  - DIRAM：`142,047 / 341,760 B`（`41.56%`，剩余 `199,713 B`，较复审前减少 `2,176 B`）
- **状态**：`RELEASE CANDIDATE 1 — HARDWARE VALIDATION PENDING`

## RC2 最终交接整改（READY FOR CONTROLLED HARDWARE VALIDATION）

- **固件最小范围安全加固与版本标识**（`BUILD_PASS`）：
  - `CMakeLists.txt` 设定 `PROJECT_VER "0.6.0-rc2"`，`main/app_main.cpp` 的 `pr_status` 新增 `fw_ver` 与 `app_sha`（16 位 hex）字段；
  - `SessionZombieGuard` 新增无锁原子僵尸标志，`AudioEngine::stop_and_wait_idle()` 在录音/电台僵尸任务未退出时绝不返回 `true`；
  - `sd::unmount()` 改为返回 `bool` 并在录音写入僵尸任务存活时拒绝卸载 FATFS；`sd::detect_and_mount()`、`sd::initialize_dedicated_card()`、`sd::run_storage_check()`、`pr_reboot`、`pr_put_begin`、`pr_sd_format_dedicated_2gb` 均补充安全防护；
  - RC2 固件编译结果：`build/pocket-radio-os.bin` `2,042,304 B`（`0x1f29c0`，68% free），SHA-256 `5823836ddf2863031f5ce61d7ff04b7cc1bc9260d849bf9de09fe1c71e43c95f`；`DIRAM` `142,055 / 341,760 B`（`41.57%`，剩余 `199,705 B`）；`IRAM` `16,384 / 16,384 B`（`100.0%`）。
- **本地验收脚本与模拟串口单元测试**（`HOST_TEST_PASS`）：
  - `tools/local_hw_verify.py` 完全对齐 `main/app_main.cpp` 串口协议（移除 `help`，修正 `pr_audio_play 1`、`pr_rec_ls`、`pr_radio_ls`、`pr_synth_ls`、`pr_synth_play 1`），严格核验 `fw_ver`、`app_sha`、`heap_free`/`heap_largest`/`heap_min`、`ok=1`、`AudioState` 轮询、录音新增文件及合成器增益；
  - `tests/test_local_hw_verify.py` 8/8 模拟串口单元测试通过。
- **烧录与 SD 保护加固**（`HOST_TEST_PASS`）：
  - `tools/local_flash_and_backup.sh` 分区表不匹配时默认停止（需显式 `--full-write` + `yes`），默认不覆盖已有 `stations.json`（提供 `--merge-stations` 与 `--overwrite-stations`），强制核验 8MB 备份大小（`8,388,608 B`）与 `.sha256`。
- **云端测试与 60 秒持续压测**（`HOST_TEST_PASS` / `MOCK_TEST_PASS`）：
  - `python3 sim/run_cloud_suite.py`：**`PASS=25, FAIL=0`**（ASan+UBSan+LSan 压测 `391` 轮 / `3.003 s`，TSan 压测 `363` 轮 / `3.002 s`）；
  - 额外 60 秒持续多线程生命周期压测（`sim/evidence/rc2_stress_60s_raw.log`，ASan+UBSan+LSan）：**`cycles=7827 elapsed=60.003s zombies=0`**；
  - `test_stage2_host.cpp` 明确标注 `NOT_VERIFIED: 0 real ambient WAV files present in sd_payload/pocketradio/ambient`；
  - 实体硬件状态：**`HARDWARE_PENDING`**（项目状态：`RC2 — READY FOR CONTROLLED HARDWARE VALIDATION`）。
