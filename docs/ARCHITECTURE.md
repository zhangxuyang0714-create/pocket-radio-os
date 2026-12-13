# Pocket Radio OS 架构与框架决策

**版本**: v0.1（阶段 0 基线）  
**目标硬件**: M5Stack Cardputer-ADV（ESP32-S3FN8，无 PSRAM，8MB Flash，ST7789V2 240×135，TCA8418 键盘，ES8311 codec，NS4150B 功放，BMI270 IMU，microSD SPI）  
**需求基线**: [SPEC_V2.md](./SPEC_V2.md)

---

## 1. 构建框架决策：ESP-IDF 5.5.5 原生 C++

### 1.1 选型结论
选定 **ESP-IDF v5.5.5 原生 C++（CMake + Ninja）** 作为唯一构建框架。

### 1.2 选型依据（基于阶段 0 实机环境审计）
1. **本机已安装且验证完备**：本机存在 `~/esp/esp-idf-v5.5.5` 与匹配的 `xtensa-esp-elf-gcc 14.2.0`、`cmake 4.2.3`、`ninja 1.13.2`。
2. **本机无已验证的 ADV Arduino 网络解码工程**：只读审计本机已有工程，`<BASELINE_REPO>/research/cardputer-deepseek-chat` 仅为一个基础 PlatformIO/Arduino 对话原型（无音频解码或电台流）；而 `<BASELINE_REPO>/firmware/gemini_cardputer` 与 `tests/hw_baseline` 均采用 **ESP-IDF v5.5.5 + `m5stack/m5unified` + `m5stack/m5gfx`**，且已在本机 Cardputer-ADV 上验证通过 LCD、TCA8418 键盘、ES8311、SD SPI、Wi-Fi 与 BMI270 基础驱动。
3. **无 PSRAM 设备的内存可控性**：Cardputer-ADV 仅 512KiB 片内 SRAM、无 PSRAM。原生 ESP-IDF 可精确控制 `mbedtls` 动态缓冲、`sdkconfig` 任务栈、DMA 缓冲与分块/条带局部刷新，避免 Arduino Core + `ESP8266Audio` + `WiFiClientSecure` 带来的额外堆开销与不可控内存碎片。
4. **避免重复驱动与许可证风险**：不引入 `ESP32-audioI2S`（要求 PSRAM 且为 GPL-3.0），不混用 Arduino 与原生 IDF 两套底层驱动。

### 1.3 核心组件映射

> **板级驱动统一决策（阶段 1 确认）**：`main/idf_component.yml` 显式依赖 `m5stack/m5unified: "0.2.23"`（自动拉取兼容的 `m5stack/m5gfx`）。内部 I2C（SDA G8 / SCL G9）、ST7789V2 显示、ES8311 关断寄存器写入（0x18）、BMI270 IMU（0x69）、G10 电池读数及 TCA8418（0x34）I2C 轮询均统一通过 `M5Unified / M5GFX`（`M5.In_I2C`）完成；**不另起第二套 IDF `i2c_master` 驱动**，避免与 M5GFX/M5Unified 底层 legacy I2C 驱动产生总线所有权冲突。

| 子系统 | 选定方案 | 参考来源 |
|---|---|---|
| 板级与显示 | `m5stack/m5unified: "0.2.23"` + `m5stack/m5gfx`（240×24 行条带局部刷新，无全屏双缓冲） | `M5Unified`、`M5GFX`、`gemini_cardputer` |
| 中文字体 | `zhfont::` 契约接口：优先链接离线 Noto Sans CJK SC 点阵（`zh_font.cpp` + `zh_font_data.c`），未生成前由 `zh_font_stub.cpp`（`efontCN_12/16`）兜底；大号数字用内置 ASCII 字体 | `zh_font.h`、Noto CJK SC |
| 键盘输入 | 基于 `M5.In_I2C` 的 TCA8418 (0x34) 5ms 轮询驱动 + 固件去抖/限键长按连发 + 唯一 `KeyBinding` 表 | `M5Cardputer`、`gemini_cardputer/keys.cpp`、`KEYBOARD_TEST.md` |
| 音频编解码与功放 | 启动即通过 `M5.In_I2C` 执行 ES8311 (0x18) `codec_off()` 关断底噪；阶段 2 起复用单所有者音频引擎 | `AUDIO_TEST.md`、`gemini_cardputer/audio_ctrl.cpp`、`adv-player` |
| MP3 解码 | 轻量单声道/立体声定点 `minimp3`（阶段 2/4 启用） | `adv-player/lib/minimp3` |
| 网络与电台流 | `esp_wifi` + `esp_netif` + `esp_event`（异步扫描、STA/IP 分离、NVS `wifi_cfg` 存凭据）+ 启用证书验证的 `esp-tls`（禁用不安全跳过校验） | `gemini_cardputer`、ESP-IDF Wi-Fi API |
| 存储与配置 | `esp_vfs_fat_sdspi`（`SPI2_HOST` 10MHz、`format_if_mount_failed=false`）+ `cJSON` 校验 + 独立 NVS | `gemini_cardputer/sd_storage.cpp`、ESP-IDF FatFS / NVS |
| 姿态与电池 | `M5.Imu`（BMI270 0x69）低频重力向量变化唤醒 + `M5.Power`（G10 ADC1 估算电压/百分比） | `tests/hw_baseline`、`gemini_cardputer/hw_control.cpp` |

---

## 2. 模块所有权边界

严格遵循单一资源所有者原则，禁止多个页面或业务模块直接操作硬件外设：

1. **`AudioEngine`（唯一音频与 I2S/ES8311 所有者）**
   - 独占 I2S TX/RX 通道、ES8311 寄存器状态、音频 DMA 与解码/录音任务。
   - 状态机：`IDLE / CONNECTING / BUFFERING / PLAYING / PAUSED / RECORDING / SAVING / STOPPING / ERROR`。
   - 对外接口：`startRadio(id)`、`startAmbient(id)`、`startPreset(id)`、`startRecord()`、`pause()`、`stop()`、`setVolume(pct)`、`status()`。
   - 生命周期规则：切换源时先发送停止信号并等待旧任务退出确认，释放 decoder / socket / DMA / 文件句柄后再启动新源；停止音频后按规则主动关断 ES8311（避免芯片复位残留噪声）。
   - 线程约束：音频任务优先级高于 UI；UI 仅通过 FreeRTOS 队列投递命令与读取只读快照，严禁在 ISR 中分配堆或读写 SD。

2. **`KeyRouter` + 唯一 `KeyBinding` 表（唯一输入与快捷键所有者）**
   - 接收 TCA8418 原始按键事件，完成去抖、长按判定、Fn/Aa 物理组合识别及熄屏唤醒拦截。
   - 唯一 `KeyBinding` 表同时驱动：**全局/页面动作路由**、**H 快捷键帮助页面文本**、**字库字符清单校验**，禁止在各页面私自重定义 `H`、`-`、`=`、`删除` 等全局按键。
   - 页面仅接收语义动作（或仅在 Wi-Fi 密码输入页接收带 Fn 例外规则的文本输入事件）。

3. **`ContentStore`（唯一 SD 内容与配置所有者）**
   - 统一管理 `/pocketradio/` 下的 JSON 配置（`stations.json`、`favorites.json`、`library.json`、`presets.json`、`settings.json`）及 WAV 索引。
   - 校验 `version:1`、路径安全（拒绝 `..` 与绝对路径）、字段边界；写入采用“临时文件 → sync → 备份 → 重命名”策略，启动时检验副本。
   - 对外接口：`reload()`、`listStations()`、`listSounds()`、`savePreset()`。

4. **`PowerManager`（唯一屏幕、唤醒与定时所有者）**
   - 管理 LCD 背光调暗（60s）→ 熄屏（120s）、BMI270 重力向量变化防抖唤醒、按键唤醒与独立单调时钟睡眠定时器（最后 10s 通知 `AudioEngine` 渐弱停止）。
   - 播放/录音期间禁止 Deep Sleep；无音频及离线时关闭 Wi-Fi/BLE 与麦克风 RX，默认关闭 RGB LED 与按键音。

5. **`UI`（无阻塞显示渲染）**
   - 独占 ST7789V2 240×135 绘制与全局暖灰/琥珀主题（`#191915` / `#E8DEC5` / `#969384` / `#E6AE60` / `#464238` / `#CF675A`）。
   - 接口：`dispatch(KeyEvent)`、`renderDirty()`。采用裁剪区域局部刷新或 240×16/24 行条带缓冲，禁止申请整屏 RGB565 双缓冲（64,800B）。
