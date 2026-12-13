# Pocket Radio OS — 云端 Agent 交接审计报告（Stage 2 完成基线）

**审计日期**: 2026-12-09  
**当前提交基线**: `ac46aeb`（`Verify Stage 2 ES8311 unmute fix on hardware via pr_codec_regs`）  
**目标硬件**: M5Stack Cardputer-ADV（ESP32-S3FN8，无 PSRAM，8MB Flash，ST7789V2 `240x135`，TCA8418 `0x34` 56 键，ES8311 `0x18` codec，NS4150B 功放，BMI270 `0x69` IMU，microSD SDSPI，原装耳机硬件切换静音）  
**需求唯一基线**: [SPEC_V2.md](./SPEC_V2.md) + [Pocket_Radio_OS_V2_UI.jpg](./Pocket_Radio_OS_V2_UI.jpg) + [Pocket_Radio_OS_键位图.jpg](./Pocket_Radio_OS_键位图.jpg)  
**架构与进度日志**: [ARCHITECTURE.md](./ARCHITECTURE.md)、[STAGE1_FIRMWARE.md](./STAGE1_FIRMWARE.md)、[AMBIENT_ASSETS.md](./AMBIENT_ASSETS.md)、[../PROGRESS.md](../PROGRESS.md)

---

## 1. 阶段完成度总览（Stage 0–6）

| 阶段 | 状态 | 完成内容与关键证据 | 后续云端优先级 |
|---|---|---|---|
| **Stage 0** 环境审计与选型 | **100% 完成** | 选定 **ESP-IDF v5.5.5 原生 C++** + `m5stack/m5unified: "0.2.23"` + `m5stack/m5gfx: 0.3.1`；完成 8MB 原厂备份清单（见 [HARDWARE_BACKUP.md](./HARDWARE_BACKUP.md)） | 只读参考 |
| **Stage 1** 中文 UI / 键盘 / Wi-Fi / SD | **100% 真机验收通过** | `240x135` 暖灰/琥珀条带 UI（`offset_rotation=1` 适配 `setRotation(0)`）；离线 Noto Sans CJK SC 点阵（`S12/S16/S20` 共 `525,798` B，0 缺字）；TCA8418 56 键 + 唯一 `kKeyBindings[]` 路由 + `H` 帮助页；Wi-Fi 异步扫描 + NVS 存凭据；2GB FAT16 SD 卡挂载与双确认初始化；USB 绿色充电状态显示 | 仅按需扩展 i18n/Help 条目 |
| **Stage 2** 本地音频 / 电源 / 6 段 CC0 素材 | **100% 完成并经真机试听正常** | 统一 `AudioEngine`；SD WAV 流式循环与交叉淡化；白/粉/棕实时噪音；`PowerManager`（60s 调暗、120s 熄屏、BMI270 重力向量防抖唤醒、睡眠定时最后 10s 渐弱）；6 段 CC0 WAV 转码落卡；**ES8311 解静音修复**（`09=0C, 0E=02, 12=00, 13=10, 31=00, 32=BF`）+ 二次方音量曲线 + `OK` 键直接播放；用户真机试听确认正常 | 保持回归不回退 |
| **Stage 3** 录音机 | **0%（占位页）** | 当前 `main/ui/screens_placeholders.cpp` 仍为录音占位页；`AudioEngine` 仅开启 I2S TX，尚未初始化 I2S RX 与 ES8311 麦克风采集路径 | **P0 第一优先级** |
| **Stage 4** 网络电台 | **0%（占位页）** | 当前 `screens_placeholders.cpp` 渲染静态示例电台；`sd_payload/pocketradio/radio/stations.json` 为禁用占位；尚未实现 HTTP(S) MP3 流 / ICY metadata / `minimp3` 解码 / `tools/check_streams.py` | **P0 第二优先级** |
| **Stage 5** 声音合成 | **0%（占位页）** | 当前 `screens_placeholders.cpp` 渲染静态混音条；尚未实现多轨 16kHz 定点混音器与 `presets.json` 原子保存 | **P1 第三优先级** |
| **Stage 6** 整机集成与压测 | **0%** | 需五功能完整联测、50 次模式切换堆稳定性测试、长时间断网/重连/息屏耗电记录与中文用户手册 | **最后收敛** |

---

## 2. 安全审计与资源预算

### 2.1 安全与隐私审计结论
- **仓库与历史扫描**：已检索 `HEAD` 及最近提交、`main/`、`tools/`、`sd_payload/`、`docs/` 与 `PROGRESS.md`，**未发现任何明文 Wi-Fi SSID/密码、API Key、Bearer Token 或用户私钥**。
- **Wi-Fi 凭据隔离**：设备运行期连接的 Wi-Fi 凭据仅存于芯片内部 NVS（`wifi_cfg` 命名空间），且 `sdkconfig.defaults` 设置了 `CONFIG_ESP_WIFI_NVS_ENABLED=n` 由应用代码显式管理、日志脱敏不打印密码。
- **原始 Flash 备份隔离**：`backups/flash-backup-2026-12-08-pre-pocketradio.bin`（8MB）可能含出厂 NVS 数据，已由 `.gitignore` 忽略并在所有云端交接包中**强制排除**，只保留在本地电脑。

### 2.2 Flash、SRAM 与实际堆余量（ESP32-S3FN8，无 PSRAM）
- **分区表（[partitions.csv](../partitions.csv)）**：`nvs` `0x6000`、`phy_init` `0x1000`、`factory` `0x600000`（`6 MiB`）。
- **当前固件体积（`ac46aeb` 基线镜像 `ef49f907...` / `4b9ed3b2...`）**：
  - `build/pocket-radio-os.bin`：`1,618,560` B（`0x18b280`），`app` 分区剩余 `4,672,896` B（**剩余 `74%`**）。
  - 静态 DIRAM：`130,879 / 341,760` B（`38.30%`）；IRAM：`16,384 / 16,384` B（`100.0%`，**注意 Stage 3/4 新增热路径函数勿滥用 `IRAM_ATTR`**）；Flash Code `.text`：`783,264` B；Flash Data：`713,212` B。
- **真机实测内部堆（Wi-Fi `wifi=3` + SD `sd=1` 同时在线）**：
  - 待机状态（`pr_status`）：`heap_free=179,464` B、`heap_largest=135,168` B、`heap_min=173,864` B。
  - 播放 `01_rain.wav` 中（`pr_audio_status`）：`heap_free=170,116` B、`heap_largest=129,024` B、`underrun=0`、`stack_hwm=1952` B（任务栈 `6,144` B）。
  - 停止播放后（`pr_audio_stop`）：`heap_free=179,444` B、`heap_largest=135,168` B（无内存泄漏）。
- **结论**：当前堆余量超过 `170 KiB`（最大连续块 `129 KiB+`），完全足够在无 PSRAM 条件下承载 Stage 3 流式录音、Stage 4 `mbedtls` TLS 握手（已开启 `CONFIG_MBEDTLS_DYNAMIC_BUFFER=y` 等三项动态释放）与 `minimp3` 定点解码。

---

## 3. 硬件铁律与防踩坑清单（云端 Agent 必读）

1. **共享内部 I2C 总线与互斥锁（[main/board/board.cpp](../main/board/board.cpp)）**
   - `SDA=GPIO8, SCL=GPIO9` 挂载了 TCA8418（`0x34`）、ES8311（`0x18`）、BMI270（`0x69`），全部通过 `M5.In_I2C` 通信。
   - **禁止新建第二套 `i2c_master` 驱动**；任何读写 ES8311 / 传感器寄存器都必须用 `board::i2c_lock()` / `board::i2c_unlock()` 包裹。

2. **I2S 引脚、无 MCLK 时钟与 ES8311 状态机（[main/audio/audio_engine.cpp](../main/audio/audio_engine.cpp)）**
   - 当前配置引脚：`kPinBclk = GPIO_NUM_41`、`kPinWs = GPIO_NUM_43`、`kPinDout = GPIO_NUM_42`，`mclk = I2S_GPIO_UNUSED`。Cardputer-ADV ES8311 的 MIC 数据线在 `GPIO_NUM_46`（Stage 3 开启 RX 通道前请先对照 `references/` 或本机硬件基线再次核实）。
   - **无 MCLK 铁律**：ES8311 使用 BCLK 作为主时钟（`reg 0x01 = 0xBF`，bit7=1），**必须先启动 I2S 产生 BCLK，再执行 `codec_on_es8311(...)`**。
   - **解静音铁律**：开机 `board::codec_off()` 会写入 `0x31=0x60`（DAC 静音）和 `0x0E=0x6A`（调制器掉电）。ES8311 寄存器在 ESP32 软重启时可能保持，因此开启 DAC 时必须显式写入 `0x09=0x0C`、`0x0A=0x0C`、`0x0E=0x02`、`0x31=0x00`、`0x32=0xBF`；停止音频或录音结束后必须调用 `board::codec_off()` 关断底噪。

3. **显示旋转与零双缓冲（[main/board/board.cpp](../main/board/board.cpp) / [main/ui/ui_manager.cpp](../main/ui/ui_manager.cpp)）**
   - `M5GFX 0.3.1` 对 Cardputer-ADV 已内置 `offset_rotation=1`，**必须保持 `setRotation(0)`** 才能得到横向正向 `240x135`；切勿再改成 `setRotation(1)`。
   - 严禁创建整屏 RGB565 双缓冲（64,800 B），继续使用行条带或裁剪区局部刷新；且仅在 `ui_task` 内调用绘制。

4. **唯一键盘路由表与 i18n/离线字库管线**
   - 全局物理键映射全部集中于 [main/input/key_router.cpp](../main/input/key_router.cpp) 的 `kKeyBindings[]`，禁止在各页面自行重定义 `H`、`=`、`-`、`删除`、`空格`。
   - **禁止在 `main/` 硬编码中文或 UI 文案**。任何新增文案必须写入 [assets/i18n/zh_CN.json](../assets/i18n/zh_CN.json)，然后按顺序执行：
     ```bash
     python3 tools/i18n/gen_i18n.py
     ./tools/fontgen/gen.sh
     ```
     必须确认输出 `Validation: PASS` 且 0 缺字（注意：`fontgen` 缓存位于被 `.gitignore` 忽略的目录，若云端无预下载 TTF 字体，请先确认 `assets/fonts/` 是否有字体文件或使用系统 Noto CJK 字体路径）。

5. **SD 卡与安全持久化**
   - `esp_vfs_fat_sdspi` 使用 `format_if_mount_failed=false`，严禁任何模块擅自调用格式化。
   - SD 写入（如 Stage 3 录音 WAV、Stage 5 `presets.json`、Stage 4 `favorites.json`）必须校验路径禁止 `..` 与绝对越界，JSON 修改采用“临时文件 → `fsync` → 原子重命名 / `.bak` 校验”。

---

## 4. 现有串口诊断命令协议（`115200`，USB-Serial-JTAG）

固件内置非阻塞串口命令行（[main/app_main.cpp](../main/app_main.cpp#L153-L350)），方便真机自动化回归验证：

| 命令 | 输出前缀 | 说明 |
|---|---|---|
| `pr_status` | `@STATUS` | 屏幕宽高/旋转、USB 供电、电池电压/百分比、Wi-Fi 状态、SD 状态、内部堆/最小堆 |
| `pr_sd_info` / `pr_sd_ls` / `pr_sd_check` | `@SD_INFO` / `@SD_LS_END` / `@SD_CHECK` | SD 卡容量/文件系统、递归目录清单、读写与 WAV/JSON 数量自检 |
| `pr_audio_play <1..9>` / `pr_audio_pause` / `pr_audio_stop` | `@AUDIO_PLAY` / `@AUDIO_PAUSE` / `@AUDIO_STOP` | 播放/暂停/停止 1–6 SD WAV 与 7–9 算法噪音 |
| `pr_audio_status` | `@AUDIO_STATUS` | 音频状态机、当前曲目 ID、采样率、音量、欠载计数、播放时长、任务栈水位、堆统计 |
| `pr_codec_regs` | `@CODEC_REGS` | 加 `i2c_lock()` 只读输出 ES8311 `00,01,02,09,0D,0E,12,13,31,32,37` 寄存器 |
| `pr_put_begin/chunk/end/abort` | `@PUT_*` | 通过串口分块+CRC32 上传文件到 `/sd/pocketradio/`（配合 `tools/upload_sd_serial.py`） |
| `pr_reboot` | — | 安全停音频、落盘设置、卸载 SD 后重启 |

> **给云端 Agent 的扩展约定**：Stage 3 建议补充 `pr_rec_start`、`pr_rec_stop`、`pr_rec_play <file>`、`pr_rec_ls`；Stage 4 建议补充 `pr_radio_play <slot>`、`pr_radio_stop`、`pr_radio_status`；Stage 5 建议补充 `pr_synth_play <preset>`、`pr_synth_save`。

---

## 5. Stage 3–6 实施蓝图与验证命令

### 5.1 Stage 3（录音机）实施要点
1. **架构扩展（`AudioEngine` 单一所有者）**：
   - 在 `audio::AudioEngine`（[main/audio/audio_engine.h](../main/audio/audio_engine.h)）增加 `start_record()`、`start_record_file_play(const char* path)`、录音时长/剩余空间快照字段。
   - **I2S 双工策略**：检查 ESP-IDF `I2S_NUM_0` TX/RX 协同方式（若与 ES8311 全双工配置共享同一时钟或先卸载 TX 再装 RX；务必先写测试验证）。切忌在 UI 或录音页面另开第二个 `i2s_new_channel`。
   - **ES8311 ADC 序列**：启动 I2S 产生 BCLK 后，配置 ES8311 MIC PGA、ADC 通道及采样率 `16000 Hz / 16-bit / mono`；停止录音后调用 `board::codec_off()` 并恢复待机静音。
2. **流式写卡与异常断电恢复（[docs/SPEC_V2.md](./SPEC_V2.md#L441-L444)）**：
   - 使用固定环形缓冲解耦 I2S RX 与 FatFS 写入，先写入 `/sd/pocketradio/recordings/REC_XXXXXX.tmp`（占位 44B WAV 头），每 N 秒适度 `fsync`，停止时回填 `RIFF`/`data` 字节数并重命名为 `.wav`。
   - 剩余空间低于 `10 MiB` 预警/安全停止并给出中文提示；开机扫描 `.tmp` 若存在且含完整 PCM 数据，按完整样本对齐截断并恢复（保留安全校验与提示，不破坏既有正常录音）。
   - 保持 `PowerManager` 录音期间禁止 Deep Sleep，允许 120s 熄屏后台继续录音，唤醒后刷新实际录制时长。
3. **UI 与 i18n**：
   - 新建 `main/ui/screens_recorder.cpp`，替换 `screens_placeholders.cpp` 中的录音占位函数并更新 `main/CMakeLists.txt`；支持波形条/电平预览、暂停/恢复、文件列表、回放（走共享 `AudioEngine`）、二次确认删除。

### 5.2 Stage 4（网络电台）实施要点
1. **PC/云端电台预检脚本（`tools/check_streams.py`）**：
   - 按 `SPEC_V2.md` 7.1 节查询 Radio Browser（带规范 User-Agent 限速）、跳过 HLS/DRM/私有协议、用 `timeout 20s ffprobe` 实测音频流格式（`codec_name=mp3` 优先，AAC-LC 作 P1），生成可用条目写入 `sd_payload/pocketradio/radio/stations.json`（失败或不可达条目保持 `enabled: false` 并真实记录原因，不编造电台）。
2. **设备端流式解码**：
   - 引入轻量定点 `minimp3`（MIT/CC0 兼容，注意记录进 `THIRD_PARTY_NOTICES.md`），实现有界环形缓冲 + `esp_http_client`（开启 `esp_crt_bundle_attach` 证书验证）+ ICY metadata（`icy-metaint`）解析剥离 + 有限重定向与断网重连 + 缓冲欠载静音与 `AUDIO_ERROR` 中文提示。
   - **关键点**：`AudioEngine` 运行 MP3 流时不要额外并发第二路 MP3 解码器，严密监控 `heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)`。

### 5.3 Stage 5（声音合成）实施要点
- 固定 `16000 Hz / 16-bit / mono`，按 `256` 样本块在 `AudioEngine` 内执行 `int32_t` 累加与 Q15 饱和限幅输出（至少 1 路 SD WAV + 算法噪音或 2 路 WAV + 音量调节），支持保存/加载 `sd_payload/pocketradio/synth/presets.json`。

### 5.4 云端构建与宿主单测命令
- **宿主单元测试（无硬件即可在云端运行）**：
  ```bash
  g++ -std=c++17 -Wall -Wextra -Werror -O2 -Imain \
    tests/test_stage2_host.cpp main/ambient/noise_generator.cpp main/ambient/wav_source.cpp \
    -o /tmp/test_stage2_host && /tmp/test_stage2_host
  ```
  （云端每完成一个 Stage，请新增对应宿主单测，覆盖 WAV 头生成/截断恢复、ICY 解析、混音限幅防削波等纯逻辑。）
- **ESP-IDF 固件编译与资源统计**：
  ```bash
  . ~/esp/esp-idf-v5.5.5/export.sh
  idf.py build size
  ```
  （若云端需要兼容无硬件的 `managed_components` 拉取，依赖版本锁定在 `main/idf_component.yml` 与 `dependencies.lock` 中。）
- **回传本机后刷写命令（保留 NVS Wi-Fi 与 SD 内容）**：
  ```bash
  idf.py -p /dev/ttyACM0 flash
  ```

---

## 6. 可直接发给云端 Agent 的启动 Prompt

```text
你正在接手 ESP32-S3（M5Stack Cardputer-ADV，无 PSRAM，8MB Flash）开源/本地工程 Pocket Radio OS 的后续开发。

请先按顺序只读阅读以下文档再动手改代码：
1. README.md
2. docs/CLOUD_HANDOFF_AUDIT.md（必读：包含已完成现状、I2C 锁/无 MCLK ES8311/M5GFX offset_rotation=1/i18n/唯一 KeyBinding 表等硬件铁律）
3. docs/SPEC_V2.md 与 PROGRESS.md

当前进度：Stage 0、Stage 1、Stage 2（含 ES8311 解静音与真机外放试听）已全部完成并通过验证（commit ac46aeb）。
你的下一阶段任务是【仅执行 Stage 3：录音机】：
- 在 AudioEngine 单一所有者中扩展 I2S RX 与 ES8311 麦克风采集、有界环形缓冲流式写入 `/sd/pocketradio/recordings/REC_XXXXXX.tmp -> .wav`、剩余空间 <10MB 保护与开机 `.tmp` 断电恢复；
- 替换 `main/ui/screens_placeholders.cpp` 中的录音占位页为 `main/ui/screens_recorder.cpp`（支持波形/电平、暂停/恢复、列表回放与二次确认删除）；
- 所有新增 UI 文本必须经过 `assets/i18n/zh_CN.json` -> `python3 tools/i18n/gen_i18n.py` -> `./tools/fontgen/gen.sh`（0 缺字）；
- 新增宿主单元测试验证 WAV 头构建、块写入回填与断电 `.tmp` 恢复边界；
- 用 `idf.py build size` 验证固件可编过且记录 `heap` / `DIRAM` / `IRAM` 变化，并在 `PROGRESS.md` 记录 Stage 3 详情及本机刷写后待用 `pr_rec_*` 验证的测试步骤（若云端无连接真机，严禁伪造真机结果，明确标注“待回传真机实测”）。
```
