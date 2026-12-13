# Pocket Radio OS 阶段 1 固件设计说明

**基线版本**: Stage 1 v0.1（ESP-IDF v5.5.5 + `m5stack/m5unified: 0.2.23`）  
**需求基线**: [SPEC_V2.md](./SPEC_V2.md) · [ARCHITECTURE.md](./ARCHITECTURE.md)

---

## 1. 参考源码与复用说明（只读引用，未修改原工程）

阶段 1 实现借鉴并适配了用户本机已验证的 Cardputer-ADV 参考资料：

| 模块 | 本项目实现 | 只读参考来源 |
|---|---|---|
| 板级初始化与 ES8311 关断 | `main/board/board.cpp` (`board::init`, `board::codec_off`) | `<BASELINE_REPO>/AUDIO_TEST.md`、`<BASELINE_REPO>/firmware/gemini_cardputer/main/audio_ctrl.cpp` |
| TCA8418 键盘扫描与物理映射 | `main/board/tca8418_keys.cpp` | `<BASELINE_REPO>/KEYBOARD.md`、`KEYBOARD_TEST.md`、`<BASELINE_REPO>/firmware/gemini_cardputer/main/keys.cpp` |
| BMI270 姿态与 G10 电池估算 | `main/board/board.cpp` (`read_imu`, `read_battery`) | `<BASELINE_REPO>/firmware/gemini_cardputer/main/hw_control.cpp`、`<BASELINE_REPO>/tests/hw_baseline/main/main.cpp` |
| SDSPI 引脚与 FatFS 挂载 | `main/storage/sd_manager.cpp` | `<BASELINE_REPO>/firmware/gemini_cardputer/main/sd_storage.cpp`、`tests/hw_baseline/main/main.cpp` |
| IDF 配置与内存优化项 | `sdkconfig.defaults`（保留 mbedtls 动态缓冲与 LFN；**已移除** `CONFIG_ESP_TLS_INSECURE` 与 `CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY`） | `<BASELINE_REPO>/firmware/gemini_cardputer/sdkconfig.defaults` |

---

## 2. 关键设计与契约

### 2.1 分区与构建配置
- `partitions.csv`（8MB Flash）：
  - `nvs` (`0x9000`, `0x6000`)
  - `phy_init` (`0xf000`, `0x1000`)
  - `factory` (`0x10000`, `0x600000` = 6 MiB)
  - 其余约 1.9 MiB 留空供后续 OTA 规划。
- `main/CMakeLists.txt` 自动检测 `ui/font/zh_font.cpp`：存在时编译 `ui/font/zh_font.cpp` + `ui/font/zh_font_data.c`，否则编译 `ui/font/zh_font_stub.cpp`。

### 2.2 字体与本地化（i18n）
- 唯一字符串字典：`assets/i18n/zh_CN.json`（完整包含 SPEC_V2 第 5 节全部条目及阶段 1 新增页面文本）。
- 代码生成器：`tools/i18n/gen_i18n.py`（仅使用 Python 标准库）生成 `main/ui/i18n_zh.h`，UI 层全部通过 `i18n::` 引用可见文字。
- `zh_font_stub.cpp`：在离线字库未生成时，用 M5GFX `efontCN_12` / `efontCN_16`（`S20` 暂以 `efontCN_16` 替代）实现 `zh_font.h` 全套契约（UTF-8 容错解码、缺字回退 `□`、按像素测宽及整字符截断加 `"…"`）。
- 大号数字（电台频率 `101.7`、录音计时 `00:00`）使用 M5GFX 内置 `FreeSansBold18pt7b`，不经过 `zhfont`。

### 2.3 唯一 `KeyBinding` 表与 `KeyRouter`
- `main/input/key_router.cpp` 中的 `kKeyBindings[]` 同时驱动：
  1. 全局与输入模式动作路由；
  2. `H` 快捷键帮助页面（第 1 页、第 2 页，以及文本输入页触发时的第 3 页 `Fn` 规则）。
- 全局规则：
  - `H` 在任意页面开关帮助并恢复原页；`-` / `=` 调节全局音量并弹出底部提示；`删除` 返回（密码编辑未提交时二次确认放弃）；`空格` 播放/暂停占位；`OK` 确认。
  - 橙色 `;` / `.` / `,` / `/` 直接作为 ↑/↓/←/→（兼容 `Fn+方向键` 但每次按下只触发一次）；仅音量与方向键支持长按连发（420ms 起跳，90ms 连发）。
  - 熄屏唤醒：`H` 首按亮屏并打开帮助；`-`/`=` 亮屏并调音量；其余键首按仅亮屏防误触。
  - 密码/SSID 输入：`Aa`（支持按住 Shift 与单按切换大小写锁定）控制字母大小写；独立 `H/-/=/删除/空格/方向键/OK` 保持全局语义；`Fn+H/-/=/空格/删除/; , . /` 输入被占用的字符与标点；另提供可打印 ASCII（`0x20..0x7E`）全字符表弹窗。

### 2.4 UI 渲染与内存预算
- 严格遵循 240×135 复古暖灰/琥珀主题（`#191915` / `#E8DEC5` / `#969384` / `#E6AE60` / `#464238` / `#CF675A`）。
- 仅使用单一 `240×24` RGB565 行条带 `M5Canvas`（11,520 字节）配合裁剪区域推屏与局部直接绘制，**不使用**全屏双缓冲。
- 严格只保留 5 个一级功能（网络电台、环境声音、录音机、声音合成、系统设置）+ 首页 + 快捷键帮助 + 系统设置子页（无线网络、存储卡检查、键盘诊断、关于）。

### 2.5 Wi-Fi 与 SD 卡
- **Wi-Fi**：`esp_wifi` 异步扫描（扫描完成立即释放 AP 记录），分离处理 `WIFI_EVENT_STA_CONNECTED` 与 `IP_EVENT_STA_GOT_IP`，凭据存 NVS `wifi_cfg` 命名空间，严禁向串口日志打印密码；支持开关、扫描列表、隐藏 SSID、断开、重连、忘记网络。
- **SD 卡**：SDSPI（CS G12、MOSI G14、SCK G40、MISO G39，初始 10MHz），挂载强制 `format_if_mount_failed = false`；区分未插卡、通信失败、文件系统不支持、只读/I/O 错误；支持重新检测、受控临时文件读写校验、内容重载，以及需核对卡名/容量并二次 `OK` 确认的专用卡初始化（优先 FAT16，失败后回退 FAT32，创建 `/pocketradio/` 默认文件）。
