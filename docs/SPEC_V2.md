# Pocket Radio OS｜Cardputer-ADV 中文复古音频固件（修订版 V2）

**开发规格书 / Antigravity 交接文档 · v0.1 · 2026-12-08**  
状态：公开资料预研完成；尚未在用户电脑编译、实机验证或下载第三方源码。本文是唯一需求基线，UI 设计为强制约束，代码片段为可落地的模板，不是已经验证的完整固件。

## 0. 给开发代理的任务（首先阅读）

在用户已安装 ESP32 工具链的 Linux 电脑上，为 **M5Stack Cardputer-ADV（不是原版或 v1.1）** 开发一个独立固件。先只读检查现有项目、ESP-IDF（用户先前使用 5.5.5）、PlatformIO、编译器、Python、Git、串口和已有可复用驱动；不要重装环境、升级系统、覆盖旧项目或擅自刷机。新项目独立目录 `pocket-radio-os/`。优先复用已验证的 ADV 驱动，技术栈以本机可重复构建为准。不要浪费 AI 额度重新做广泛调查；按本文链接和阶段清单执行，逐阶段提交变更、编译结果、内存数据和未解决问题到 `PROGRESS.md`。用户确认后再刷机。禁止擦除未授权设备。用户已授权在阶段1对专用 2GB microSD 卡进行一次初始化格式化；阶段0仍只读。仅在确认目标卡身份和容量后执行，绝不格式化电脑磁盘或其他卡。

**最终产品只有五个一级功能：网络电台、环境声音、录音机、声音合成、系统设置。** 不加入天气、时钟应用、番茄钟、AI、SSH、通用音乐播放器、游戏、云端录音或无关功能。UI 全部为简体中文，名称、错误、设置、状态、录音提示均中文；数字、FM 频率及必要技术单位可用数字/符号，首选显示“调频”“千赫”“兆字节”。配置文件内部字段与代码标识保持英文。设备名暂用“口袋电台”。

## 1. 已确认的产品体验

- 一台可以放在桌边、床边或揣入口袋的复古收音机。实体键盘是功能键，而不是中文输入工具。无须手机即可播放，编辑内容主要通过电脑读取 SD 卡完成。
- 主界面数字 1–5 直达功能；进入各功能后数字键选择预设或当前列表中的条目。播放时可直接按键调音量，按键和拿起设备可亮屏。两分钟静止且无输入后熄屏，播放/录音不中断。
- 允许在日本听日本和中国的公开合法网络电台，例如大阪 FM802、FM COCOLO、FM大阪；上海动感101、经典947、Love Radio、第一财经；但不保证均存在可直连、可在日本播放的流。
- 本地雨声、柴火、海浪、风扇等可无缝循环，设定定时停止。生成白噪音、粉红噪音、棕噪音不需要 SD 音频文件。
- 录音机支持本地录音、回放、暂停、保存、删除确认。合成器指环境声混音和规则生成，而非弹奏电子乐器。预设保存在 SD 卡，可直接修改。
- 有线 3.5mm 耳机自动硬件切换；取消软件输出模式、手动耳机预设与耳机检测 UI。

## 2. 开源资料和源码入口（按优先级）

以下仓库及说明页已在线核对，除标注例外外可访问。引用代码前必须核对本地实际 commit、许可证及传递依赖，不把 README 的描述当作实机验证。不要混合多个固件的 UI、Wi-Fi 管理器及音频驱动。只提取相应模块。所有引用在 `THIRD_PARTY_NOTICES.md` 记录 URL、commit、文件、许可证与修改。

| 优先 | 仓库 / 文档 | 重点入口与用途 |
|---|---|---|
| P0 | [M5Stack ADV 官方中文文档](https://docs.m5stack.com/zh_CN/core/Cardputer-Adv) / [英文](https://docs.m5stack.com/en/core/Cardputer-Adv) | 硬件、下载模式、引脚、原理图 |
| P0 | [官方 ADV 原理图 PDF](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1178/Sch_M5CardputerAdv_v1.0_2025_06_20_17_19_58.pdf) | 第1页 SD/电源，第3页 ES8311、BMI270、耳机检测；已核查图像 |
| P0 | [M5Cardputer](https://github.com/m5stack/M5Cardputer) / [M5Unified](https://github.com/m5stack/M5Unified) / [M5GFX](https://github.com/m5stack/M5GFX) | 官方键盘、屏幕、设备初始化、中文字体；MIT 主库，检查字库附带授权 |
| P0 | [espp 的 Cardputer 组件](https://github.com/esp-cpp/espp/tree/main/components/m5stack-cardputer) | ESP-IDF/C++ 硬件抽象候选，ADV I2C、I2S、键盘、LCD；仅取所需组件，不强制 LVGL |
| P0 | [bigbag/cardputer_adv_player](https://github.com/bigbag/cardputer_adv_player) / [音频架构文档](https://github.com/bigbag/cardputer_adv_player/blob/master/docs/architecture-audio.md) | MIT；`src/audio_out.cpp`、`src/audio_dsp.cpp`、`src/player.cpp`、`src/decoders/`、`src/sd_browser.cpp`、`include/config.hpp`、`lib/minimp3/`；本地 WAV/MP3、ES8311、音量和任务生命周期 |
| P0 | [halbeshuhn/Cardputer-WebRadio](https://github.com/halbeshuhn/Cardputer-WebRadio) | MIT；`v3.4.0/M5Cardputer_WebRadio/`、`v3.4.0/library-patch/`；HTTPS/TLS、MP3/AAC、重缓冲、渐入、网络容错。作者报告 HTTPS 最大空闲块仅约7–9KB，不是本项目实测。HLS 不支持，不能承诺所有电台 |
| P0 | [wusiu/WebRadio_WuSiU_Cardputer_Adv](https://github.com/wusiu/WebRadio_WuSiU_Cardputer_Adv) | MIT；`src/`、`station_list.txt`；SD 列表、联网逻辑；不继承 UI |
| P0 | [bluedskim/cardputer_adv_firmware](https://github.com/bluedskim/cardputer_adv_firmware) | Apache-2.0；`src/` 下 `apps/recorder/`（以实际树为准）、`platformio.ini`；WAV 流式录音、浏览回放、停止保存 |
| P1 | [chongjiazhen/cardputer-synth](https://github.com/chongjiazhen/cardputer-synth) | MIT；`docs/design/architecture.md`、`docs/roadmap.md`；DSP、多音、滤波、调制；只研究轻量混音与振荡器 |
| P1 | [YONGHU-YUAN/cardputer-studio](https://github.com/YONGHU-YUAN/cardputer-studio) | 合成、采样、录音；确认 ADV 构建配置及许可证后才可复制 |
| P1 | [m0rg0t/catputer](https://github.com/m0rg0t/catputer) / [演示](https://m0rg0t.github.io/catputer/) | `firmware/`、`native/`、`tests/`；离线确定性生成、种子、预设、定时器。代码 MIT、资源另查 LICENSE-ASSETS.md；不移植音乐功能和猫咪 UI |
| P1 | [cyberwisk/M5Cardputer_WebRadio](https://github.com/cyberwisk/M5Cardputer_WebRadio) | WuSiU 的上游；仅参考算法，原版硬件不能直接使用 |
| P1 | [ESP8266Audio](https://github.com/earlephilhower/ESP8266Audio) / [minimp3](https://github.com/lieff/minimp3) | 前者是上述 WebRadio 的解码来源，Arduino 依赖及许可证须核对；后者轻量 MP3 解码候选 |
| 排除默认 | [ESP32-audioI2S](https://github.com/schreibfaul1/ESP32-audioI2S) | 当前主线要求 PSRAM、GPL-3.0；不能直接选为 ADV 默认音频引擎，旧版本也需验证和审查许可证 |
| P1 | [官方 UserDemo](https://github.com/m5stack/M5Cardputer-UserDemo) / [WuSiYu 改版](https://github.com/WuSiYu/M5Cardputer-UserDemo-Plus) | 有旧版 IDF4.4.6 说明；ADV 分支 URL 本次未成功打开，先 `git ls-remote --heads` 验证，不将默认分支当作 ADV 基线 |
| P0 | [Radio Browser API](https://docs.radio-browser.info/) | PC 查询电台、codec、HLS、状态、解析地址；不在设备端维护全球数据库 |
| P0 | [Noto CJK 字库](https://github.com/notofonts/noto-cjk) / [FontTools](https://github.com/fonttools/fonttools) | 简体中文 SC 字形、OFL；生成小型位图子集，授权随项目保留 |
| P0 | [Leminno 环境音素材](https://github.com/Leminno-org/ambient-sounds-library) / [Freesound](https://freesound.org/) / [API](https://freesound.org/docs/api/) | Leminno `manifest.json` 有已发布素材、来源及校验；CC0 录音和合成素材，逐条验证授权、试听后选入 |
| P0 | [ESP-IDF 5.5 电源管理](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32s3/api-reference/system/power_management.html) / [I2S](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/api-reference/peripherals/i2s.html) / [FatFS](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/api-reference/storage/fatfs.html) | I2S 时钟锁、睡眠限制、SD 挂载、文件同步 |

### 2.1 本地预取脚本（在新工作目录内执行，非必须全部下载）

优先下载第一组；避免每次让代理扫描整个 GitHub。脚本仅写新目录、不安装依赖、不运行下载的代码。网络失败时记录并停止或稍后重试。仓库含源码外的大文件时可用 partial clone。实际 commit 写入清单；复现使用记录的 commit，不自动升级。

```bash
#!/usr/bin/env bash
set -euo pipefail
mkdir -p references
cd references
fetch() {
  local repo="$1" dir="$2"
  if [ ! -d "$dir/.git" ]; then
    git clone --depth=1 --filter=blob:none "https://github.com/$repo.git" "$dir"
  fi
  printf '%s\t%s\t%s\n' "$repo" "$(git -C "$dir" rev-parse HEAD)" "$dir" >> sources.lock.tmp
}
: > sources.lock.tmp
fetch m5stack/M5Cardputer M5Cardputer
fetch m5stack/M5Unified M5Unified
fetch m5stack/M5GFX M5GFX
fetch bigbag/cardputer_adv_player adv-player
fetch halbeshuhn/Cardputer-WebRadio webradio
fetch wusiu/WebRadio_WuSiU_Cardputer_Adv webradio-sd
fetch bluedskim/cardputer_adv_firmware recorder-ref
fetch chongjiazhen/cardputer-synth synth-ref
fetch m0rg0t/catputer catputer-ref
# 选定 ESP-IDF 原生方案再取 espp；不要把所有参考仓库加入构建。
# fetch esp-cpp/espp espp
mv sources.lock.tmp sources.lock
```

## 3. 硬件事实与限制

ESP32-S3FN8、双核最高240MHz、512KiB 芯片 SRAM（非可用堆大小）、8MB Flash、无 PSRAM；240×135 ST7789V2 LCD、56键 TCA8418、2.4GHz Wi-Fi、BLE、ES8311 单声道 codec、NS4150B 功放、1W 扬声器、MEMS 麦克风、3.5mm 输出、BMI270、microSD。官方规格为 1500mAh 电池（此前讨论中的 1750mAh 不作为开发依据，实机电池标签为准）。

| 信号 | 原理图/已验证参考 |
|---|---|
| 内部 I2C | SDA G8 / SCL G9；ES8311 0x18；键盘 TCA8418 0x34；BMI270 原理图标 0x69，部分库文档写 0x68，实机只读扫描并读 chip ID 确认 |
| I2S | BCLK G41、WS/LRCK G43、MCU TX G42、MCU RX G46；MCLK 原理图未连，参考 codec 初始化，勿照搬其他板 |
| SD SPI | CS G12、MOSI G14、SCK G40、MISO G39；先低速挂载实测 |
| RGB | GPIO38 控制供电，正常关闭，具体初始化查官方驱动 |
| 电池 | G10 分压检测；用实机校准，百分比标为估算，不以猜测电压判断健康度 |

**耳机自动切换**：官方说明插入 3.5mm 插头会关闭扬声器功放。原理图 `HP_DET`→Q4→`AMP_EN`，未见连接 MCU GPIO；G46 是麦克风 I2S RX。统一 ES8311 输出及主音量，不提供输出选择、不显示插入状态、不做蓝牙耳机配对（有线无需配对）、不拆机。低音量测试播放中插入/拔出，确认无须软件重启且分别由耳机/扬声器发声；如爆音或异常再调查。不保证物理插拔的绝对音量一致。官方：[ADV](https://docs.m5stack.com/zh_CN/core/Cardputer-Adv)。

**姿态限制**：原理图 BMI270 INT1/INT2 未连接。播放中 5–10Hz 低频 I2C 轮询可实现拿起亮屏；不可宣称深睡眠中 IMU 能中断唤醒。确认键盘中断线路及 S3 RTC GPIO 唤醒能力后才实现低功耗唤醒，未证实前保持轻量闲置/屏幕关闭。

## 4. UI 设计规范（不得自行更换风格）

![中文界面参考图（九页）](Pocket_Radio_OS_V2_UI.png)

![ADV 实体键盘布局与快捷键帮助](Pocket_Radio_OS_键位图.png)

上图是按 240×135 原生像素布局制作的设计稿，而非实机截图；配套 PNG 若缺失，以下坐标、字符串和线框足以独立实现。风格：深色暖灰、暖米白、琥珀色，复古高端收音机；无渐变、无彩色应用图标、无大时钟、无花哨动画。

| 元素 | RGB888 | RGB565（按常规 R5G6B5 转换） |
|---|---|---|
| 背景 | #191915 | 0x18C2 |
| 主文字 | #E8DEC5 | 0xEEF8 |
| 辅助文字 | #969384 | 0x9490 |
| 强调/选中 | #E6AE60 | 0xE56C |
| 分隔/暗轨 | #464238 | 0x4207 |
| 录音红 | #CF675A | 0xCB2B |

以 RGB888 为权威值；RGB565 可由编译期函数重新计算，确认屏幕字节序。固定布局：原点左上；x=0..239、y=0..134。全局边距 9px。状态栏 y=0..19，标题 x=9、y=4，中文 12px，右侧状态图标/电量，分隔线 y=20。内容 y=24..110，底部提示栏 y=117..131，中文 11–12px。使用裁剪矩形、按字符截断而非按 UTF-8 字节；必要时按像素测宽，省略号。高频状态仅局部刷新。避免全屏双缓冲（单张 RGB565 64,800字节），首选局部绘制或 240×16/24 行条带（7,680/11,520字节）。电池、网络、SD、月亮、播放、录音图标采用简单线条和几何形状，不依赖 emoji 字形。

### 4.1 五个一级功能、首页及系统子页面（坐标和交互）

**首页**：标题“口袋电台”；5 行，每行18px，y=24+18*i；编号 x=12，功能名 x=38，右侧说明 x=231 右对齐。选中行暗金背景，左侧2px金线。底栏“数字键选择” / “就绪”。

```text
口袋电台                      ▰
───────────────────────────────
01  网络电台               直播
02  环境声音               离线
03  录音机                 本地
04  声音合成               混音
05  系统设置               配置
数字键选择                 就绪
```

**网络电台**：顶部“网络电台”；内容第一行 x10 y26 “01 / 上海”；大频率 x10 y43 约30px 数字；台名右对齐 x231 y61 16px。y80..96 调谐刻度；范围 88–108 只是上海 FM 示例，日本台根据实际频率换为合适区间（例如76–95），没有 FM 标识的网络台隐藏刻度，用台名、状态代替。标针按频率比例定位，不伪造信号强度。底栏“直播” / “音量30% · 30分”，连接/缓冲时替换状态。

```text
网络电台                 网络 ▰
01 / 上海
101.7 调频             动感101
│╵╵╵│╵╵╵│╵╵╵│╵╵╵│╵╵╵│╵╵╵│
88            98            108
▶ 直播         音量30% · 30分
```

**环境声音**：顶部“环境声音”；x20..70 y42..82 线条雨云图标；x86 y30 “01 / 自然”，x86 y49 “夜晚雨声”（18–20px），x86 y76 “循环播放”；y97 一条细音量/进度线（标明用途，不混淆）。底栏“播放中” / “剩余29:42”。列表页使用编号、名称、可用性。

**录音机**：标题“录音机”；x10 y28 红点及“录音0008”；x120 y45 居中大数字 02:38；y79..101 单色输入电平/波形（实时采样，不使用虚假动画）；底栏“单声道” / “停止并保存”。待机页面提供“开始录音”“录音列表”，回放有时长与暂停，删除二次确认。只有录音时显示红点。

**声音合成**：顶部“声音合成”；x10 y26 “预设01 · 雨夜小屋”；三轨行 y48/68/88，编号+名称 x10，条形 x78..187，百分比右对齐 x231。数字键选择轨道，调整所选音量，支持静音；保存自定义预设，底栏“混音中” / “保存”。四轨仅为后续目标，P0两轨（至少一条算法声）稳定优先。

**设置**：顶部“系统设置”；分页5行，每行18px；左 x10 项名、右 x231 值。首屏“无线网络 已连接/未连接”“存储卡 已挂载/未挂载”“定时停止 30分”“自动熄屏 120秒”“拿起亮屏 开启”。其他页：屏幕亮度、淡出、默认音量、重新加载内容、关于。无线网络和存储卡为独立子页。底栏“确认修改” / “返回”。不加入其他主题。

### 4.2 ADV 键盘：全局交互协议（P0，禁止自行变更）

官方 [ADV 硬件](https://docs.m5stack.com/zh_CN/core/Cardputer-Adv)、[M5Cardputer Keyboard.h 字符布局](https://github.com/m5stack/M5Cardputer/blob/master/src/utility/Keyboard/Keyboard.h)、[Keyboard.cpp 板型选择](https://github.com/m5stack/M5Cardputer/blob/master/src/utility/Keyboard/Keyboard.cpp)、[ADV TCA8418 参考](https://github.com/kamrrillo/Cardputer-ADV-Keyboard)、[原生 IDF 可参考 espp](https://esp-cpp.github.io/espp/dev_boards/m5stack/m5stack_cardputer.html)。ADV 的 TCA8418 I²C 0x34（SDA8/SCL9，IRQ11）与旧款 GPIO 矩阵不同。官方逻辑布局如下（不是原始扫描码）：

```text
`     1    2    3    4    5    6    7    8    9    0    -    =   删除
Tab   Q    W    E    R    T    Y    U    I    O    P    [    ]   \
Fn    Aa   A    S    D    F    G    H    J    K    L    ;↑   '   OK
Ctrl  Opt  Alt  Z    X    C    V    B    N    M    ,←   .↓   /→  空格
```

| 实体按键 | 固定动作 |
|---|---|
| H | 任意页面（含录音、密码输入、弹窗）打开快捷键帮助；再按关闭，恢复原界面和焦点；不打断后台音频或录音 |
| - | 全局主音量减 |
| = | 全局主音量加 |
| 删除（Backspace） | 返回一级；首页无操作；录音未保存/密码未提交时提示，不能直接删数据 |
| 空格 | 当前播放暂停/继续；录音正在进行时暂停/继续，录音待机使用 OK 开始 |
| OK（Enter） | 确认、进入、执行选中操作；危险操作必须二次确认 |
| ;（橙色↑） / .（橙色↓） | 上下选择、列表滚动 |
| ,（橙色←） / /（橙色→） | 左右调整；播放页切换内容，合成器调整所选轨的增益（不改变主音量） |
| 1–5 首页 | 进入对应功能 |
| 1–9、0 内容/预设页 | 当前页对应槽位，0 为第10项；持久化稳定 ID 和顺序，不按文件扫描顺序重排 |

橙色箭头在普通导航中直接生效，**不要求先按 Fn**；可兼容 Fn+箭头，但必须只触发一次。H 为物理 H 键，正常情况下不区分 Aa 大小写。禁用旧的 A/D、W/S、Fn+R、Fn+L、Fn+空格、T 等快捷键（未获用户指定；功能由菜单访问）。所有全局操作由中央 KeyRouter 统一处理，页面只接收语义动作；禁止每个应用自定义 H、主音量、返回。先去抖，长按仅音量及方向键重复；H/OK/数字/返回仅按下边沿一次。熄屏后 H 首次按下直接亮屏并打开帮助；音量键亮屏且执行；其他键首按仅唤醒，防误触。帮助页不自动关闭、不影响定时任务；H/返回关闭帮助，上下翻页；帮助中音量仍有效。

**密码输入的必要例外（不改变全局单键语义）**：设置中支持本机输入 Wi-Fi SSID/密码，普通字母及数字用于输入而不是跳预设，Aa 控制大小写。单独 H、-、=、删除、空格、方向键、OK 仍保持上表语义（无播放时空格无操作）。输入页内专用 Fn+物理键用于输入被占用字符：Fn+H 输入 h（Aa 控制 H），Fn+- 输入 `-`，Fn+= 输入 `=`，Fn+空格输入空格，Fn+删除删除一个字符，Fn+橙色箭头输入对应标点 `; , . /`（Aa 符号层也须支持）；另设“字符表”可用方向键+OK 选择全部可打印 ASCII（含 + _ 等符号），确保特殊密码可输入。禁止把 Wi-Fi 密码写日志。输入页必须显示这套规则，H 帮助额外列出输入专用页；真实 Fn 组合从物理键事件识别，不依赖官方 Fn 层字符（例如 Fn+- 会映射 F11）。普通导航仍可兼容 Fn+箭头，输入页则优先字符输入规则。用户仅确定了全局按键，本段为兼容密码输入的工程设计，须实机测试。

**H 帮助界面**：240×135 原生分辨率，沿用暖色 UI。顶部“快捷键帮助”及页码，5行每行18px。第1页 H、-、=、删除、空格；第2页 OK、↑↓、←→、数字1–5、数字1–0；输入页追加 Fn 规则分页。全局帮助内容包含全部已实现全局/当前页快捷键，按页显示；用唯一 `KeyBinding` 表同时生成动作路由、帮助条目和字库字符清单，禁止手工维护两份不一致映射。未实现的快捷键不得显示。底栏“上下翻页 / H键关闭”。

**阶段1键盘实机验收（优先于音频）**：做只读键盘诊断固件/页面，逐一按56键并记录逻辑位置、TCA8418原始码、按下/释放、Fn/Aa组合；核实映射而不是把上面逻辑行列当物理矩阵。确认 H、-、=、删除、空格、OK 和四个橙色方向键，每键在五功能及所有设置子页行为一致；录音/播放中打开帮助后继续；长按 H 不抖动；无线密码特殊字符可输入；删除不会误删录音。记录表和实拍到 `PROGRESS.md`。硬件未连接时只能编译/模拟，不能声称实测。

### 4.3 无线网络（必须设备内操作，P0）

系统设置进入无线网络：显示开关、当前 SSID、连接状态、信号强度 RSSI（dBm）、IP 地址；全局状态栏绘制真实 Wi-Fi 信号图标（关闭、未连接、连接中、已取得 IP），不将已关联误报为互联网可用。可扫描附近 2.4GHz AP，分页列出 SSID、信号与加密状态，↑↓选中，OK 输入密码/连接；支持开放网络、兼容设备的 WPA2/WPA3 Personal（实际 IDF 配置核实），隐藏 SSID 手动输入；不承诺企业认证或网页认证。保存、自动重连、断开、忘记网络、重新扫描均可在设备内完成。密码默认掩码、可显式临时显示，离开清除编辑缓冲；凭据存内部 NVS，不上 SD，不打印。用异步扫描与有限列表，扫描结束释放 AP 记录；播放中扫描若会影响声音，先提示或暂停，禁止阻塞 UI。`WIFI_EVENT_STA_CONNECTED` 与 `IP_EVENT_STA_GOT_IP` 分开处理；使用 `esp_wifi_sta_get_ap_info()` 获取 RSSI。参考 [ESP-IDF Wi-Fi](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-guides/wifi.html)。网络页原型见新版 UI，状态数字为示意。

### 4.4 存储卡检查与首次初始化（P0）

设置→存储卡：显示是否识别/挂载、物理容量、文件系统类型、文件系统总量、已用、剩余和占用条；区分未检测、通信失败、文件系统不支持、只读/写入错误（无法区分时如实显示检测失败）。使用 `sdmmc_card_t` CSD 容量与 FatFS `f_getfree()` 或等价 API，容量计算用64位；容量刷新按需，卡失效时停止相关 I/O，不能编造占用。操作：重新检测、存储检查（只读枚举及受控临时文件写读校验）、重新加载内容、初始化专用卡。检查报告含目录和可用素材数量；不自动修复/格式化。

用户已授权开发时对插在 ADV 中的**专用 2GB microSD 卡**首次格式化并部署内容。先确认是目标卡（读 CID/CSD、容量约2GB、必要时记录识别信息，不记录无关磁盘），确认非内部 Flash、非电脑磁盘。先只读检查；尽量备份已有内容，停止音频/关闭文件；优先 FAT16（传统2GB SDSC 常见格式），使用实际扇区数、FatFS 支持及电脑兼容性验证决定；若 FAT16 不成功则记录原因再试 FAT32，不用 exFAT。格式化后的实际类型必须读回验证，不能仅按容量推定。以 `format_if_mount_failed=false` 挂载；仅显式初始化流程允许格式化。实机设置页的初始化操作仍需明确中文警告及二次 OK 确认（开发代理本次已获一次性授权，不需重复询问；目标不明则停止）。创建 `/pocketradio/` 目录、只补缺失的默认文件，测试写入/读回/校验/删除临时文件，重启挂载，记录容量、已用、剩余、文件系统和校验结果。参考 [ESP-IDF FATFS](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/storage/fatfs.html)。

**固件升级与 SD 独立**：固件只刷内部 Flash，不自动格式化或重置 SD。首次部署后，目录、收藏、稳定 ID/排序、录音、合成规则、配置一律保留；禁止以新版本默认文件覆盖用户文件。缺失模板可补齐，未知版本只读报错；必要迁移须先备份，明确版本、可恢复，保留原顺序/ID。默认素材可单独更新，不能改用户排序。升级验收：更新前对 SD 用户文件做 SHA256 清单，升级后读取并对比（正常播放产生的显式数据改动单独记录）；确认预设编号、收藏、录音、配置完全保留。初始化与普通固件更新是两个独立操作。

## 5. 中文字库与本地化（强制验收）

所有固定可见字符串集中在 `assets/i18n/zh_CN.json` 或等价唯一字典。禁止把英文硬编码到 UI。固定文字以 12px 和16px（核心标签可20px）简体中文点阵/灰度位图为主；大数字使用独立 ASCII 数字字体。不要在 MCU 上加载整套十几MB的 TTF，不共享原始字体文件给设备。开发电脑从 Noto Sans CJK SC 官方来源获取字体，离线栅格化为固件内 const/Flash 位图；优先 1bpp 或2bpp，审查实际可读性后决定。12×12 1bpp 约24B/字（行对齐），16×16 1bpp 32B/字；即使额外 1000 字也可用 Flash 存放，不能整体复制到 SRAM。

生成器输入：完整 UI 字典、默认电台/环境音/合成器中文名字、数字0–9、必要ASCII、标点、常用汉字表（可选 2500–3500 常用字，先测量 Flash）。采用 Unicode codepoint 有序索引，二分查找；UTF-8 解码非法字节替换。可选 SD 扩展字库 `fonts/extra.bin` + `fonts/extra.idx`，按需读取小缓存，支持后续加入日文地名或罕见汉字，不必刷机；没有扩展字库时用 `□`，不要乱码或英文菜单回退。动态电台名可以提供中文短名 `name_zh`，不显示网络 ID3 元数据歌曲名。字库包含全部固定 UI 字符是硬性要求。

建议生成 `glyph_coverage.txt`、`font_size_report.json`，测试所有页面中文字符，任一固定字符缺失即构建失败。若 M5GFX 内置 CJK 字体已经满足尺寸和覆盖，可直接使用，仍必须逐字符验证和核对许可证。不要无故增加 LVGL/FreeType 常驻开销。以下为初始字符串全集（实现添加任何字符串都要进入字典）：

```json
{
  "home": "口袋电台",
  "radio": "网络电台",
  "ambient": "环境声音",
  "recorder": "录音机",
  "synth": "声音合成",
  "settings": "系统设置",
  "live": "直播",
  "offline": "离线",
  "local": "本地",
  "mix": "混音",
  "config": "配置",
  "ready": "就绪",
  "select": "数字键选择",
  "confirm": "确认",
  "back": "返回",
  "save": "保存",
  "cancel": "取消",
  "playing": "播放中",
  "paused": "已暂停",
  "stopped": "已停止",
  "connecting": "正在连接",
  "buffering": "正在缓冲",
  "reconnecting": "正在重连",
  "connection_failed": "连接失败",
  "network_unavailable": "网络不可用",
  "format_unsupported": "不支持此音频格式",
  "station_unavailable": "电台暂不可用",
  "certificate_error": "证书验证失败",
  "not_configured": "尚未配置",
  "empty_list": "列表为空",
  "volume": "音量",
  "mute": "静音",
  "sleep": "定时停止",
  "remaining": "剩余",
  "minutes": "分钟",
  "seconds": "秒",
  "unlimited": "不限时",
  "fade": "渐弱",
  "loop": "循环播放",
  "screen_off": "自动熄屏",
  "motion_wake": "拿起亮屏",
  "brightness": "屏幕亮度",
  "on": "开启",
  "off": "关闭",
  "wifi": "无线网络",
  "sd": "存储卡",
  "battery": "电量",
  "charging": "充电中",
  "storage": "存储容量",
  "no_card": "未检测到存储卡",
  "mount_failed": "存储卡读取失败",
  "card_removed": "存储卡已移除",
  "file_missing": "文件不存在",
  "file_invalid": "文件格式错误",
  "low_space": "剩余空间不足",
  "low_battery": "电量不足",
  "read_only": "只读模式",
  "reload": "重新加载内容",
  "about": "关于",
  "record": "开始录音",
  "recording": "正在录音",
  "stop_save": "停止并保存",
  "record_list": "录音列表",
  "mono": "单声道",
  "saving": "正在保存",
  "saved": "保存成功",
  "save_failed": "保存失败",
  "recover": "恢复录音",
  "delete": "删除",
  "delete_confirm": "确认删除此录音？",
  "protected": "已保护",
  "playback": "回放",
  "unknown_date": "日期未知",
  "preset": "预设",
  "mixing": "混音中",
  "track": "音轨",
  "nature": "自然",
  "rain": "夜晚雨声",
  "fire": "柴火燃烧",
  "ocean": "海浪",
  "train": "夜间列车",
  "forest": "森林",
  "fan": "风扇",
  "white": "白噪音",
  "pink": "粉红噪音",
  "brown": "棕噪音",
  "rain_room": "雨夜小屋",
  "night_train": "深夜列车",
  "wind": "风声",
  "tune": "调频",
  "shanghai": "上海",
  "osaka": "大阪",
  "china": "中国",
  "japan": "日本",
  "world": "国际",
  "error": "错误",
  "retry": "重试",
  "help": "快捷键帮助",
  "help_close": "H键关闭",
  "help_page": "上下翻页",
  "vol_down": "音量减",
  "vol_up": "音量加",
  "play_pause": "播放暂停",
  "up_down": "上下选择",
  "left_right": "左右调整",
  "select_number": "数字选择",
  "wifi_scan": "扫描网络",
  "wifi_scanning": "正在扫描",
  "wifi_connected": "已连接",
  "wifi_disconnected": "未连接",
  "wifi_off": "已关闭",
  "wifi_password": "输入密码",
  "wifi_forget": "忘记网络",
  "wifi_hidden": "隐藏网络",
  "wifi_signal": "信号强度",
  "wifi_ip": "网络地址",
  "wifi_show_password": "显示密码",
  "wifi_char_table": "字符表",
  "wifi_input_help": "组合键输入特殊字符",
  "sd_check": "存储检查",
  "sd_detect": "重新检测",
  "sd_mounted": "已挂载",
  "sd_unmounted": "未挂载",
  "sd_used": "已用",
  "sd_free": "剩余",
  "sd_total": "总容量",
  "sd_type": "文件系统",
  "sd_init": "初始化专用卡",
  "sd_init_warning": "初始化将清除卡内全部数据",
  "sd_confirm": "再次确认初始化",
  "sd_check_ok": "读写检查通过",
  "sd_check_fail": "存储检查失败",
  "sd_upgrade": "固件更新保留卡内数据"
}
```

## 6. SD 卡内容协议（用户专用 2GB 卡，兼容 FAT16/FAT32）

支持 FAT16/FAT32（实卡容量、SDSC/SDHC、挂载速率先验证）。`format_if_mount_failed=false`。按4.4一次性授权初始化；其他挂载失败均不自动格式化。统一根目录 `/pocketradio/`，不要污染其他固件文件。目录使用 ASCII 名称；内容文件 UTF-8 JSON，无 BOM（读取可容忍 BOM）。内部 Flash 保存启动程序、UI字库、默认配置、Wi-Fi凭据；用户数据均放卡。Wi-Fi 密码保存在 NVS，禁止写日志或导出明文到 SD；NVS 不默认等同加密存储。

```text
/pocketradio/
  radio/stations.json
  radio/favorites.json
  ambient/library.json
  ambient/01_rain.wav
  ambient/02_fire.wav
  ambient/03_ocean.wav
  ambient/04_train.wav
  ambient/05_forest.wav
  ambient/06_fan.wav
  recordings/REC_000001.wav
  synth/presets.json
  config/settings.json
  fonts/extra.bin             # 可选，按需读取
  fonts/extra.idx
  licenses/credits.txt
```

配置全部带 `version:1`，未知字段忽略，未知版本报中文提示不覆盖。最大 JSON 文件建议32KiB，条目上限128，URL≤1024字节，显示名≤64个 Unicode 字符；实际堆预算可进一步缩小并分页/流式解析。检查重复 ID、类型、非法路径、`..`、绝对路径、越界数值。卡缺失：首页、设置、内置算法噪音、内置已验证电台（如有）仍可用；录音和依赖文件的环境音禁用并提示。新增文件后通过设置重新加载列表；支持自动发现目录下 WAV（无配置时默认文件名，建议配置中文名），不要自动改用户文件。配置保存用临时文件、同步、备份与重命名；FAT 非日志文件系统，断电不能保证原子性，启动时校验并恢复有效副本。

### 6.1 `radio/stations.json` 初始候选（不是可用直播源）

```json
{"version":1,"stations":[
 {"id":1,"name_zh":"动感101","region":"上海","frequency_mhz":101.7,"band":"FM","url":"","enabled":false},
 {"id":2,"name_zh":"经典947","region":"上海","frequency_mhz":94.7,"band":"FM","url":"","enabled":false},
 {"id":3,"name_zh":"爱音乐广播","region":"上海","frequency_mhz":103.7,"band":"FM","url":"","enabled":false},
 {"id":4,"name_zh":"第一财经","region":"上海","frequency_mhz":90.9,"band":"FM","url":"","enabled":false},
 {"id":5,"name_zh":"大阪802","region":"大阪","frequency_mhz":80.2,"band":"FM","url":"","enabled":false},
 {"id":6,"name_zh":"大阪COCOLO","region":"大阪","frequency_mhz":76.5,"band":"FM","url":"","enabled":false},
 {"id":7,"name_zh":"大阪广播","region":"大阪","frequency_mhz":85.1,"band":"FM","url":"","enabled":false}
]}
```

名称为中文短名，可自行更改；频率需以电台官网核验。`favorites.json` 示例 `{"version":1,"slots":[1,2,3,4,5,6,7,null,null,null]}`。未验证项保持禁用，不提供虚假 URL。按数字选择当前槽位；未绑定显示“尚未配置”。流地址为真正公开合法 MP3/AAC 等音频源，不是电台网页 URL。导入 WuSiU 的 `station_list.txt` 仅在 PC 转换，不要求固件支持两种格式。

### 6.2 `ambient/library.json`

```json
{"version":1,"sounds":[
 {"id":1,"name_zh":"夜晚雨声","file":"01_rain.wav","icon":"rain","loop":true,"gain":0.30},
 {"id":2,"name_zh":"柴火燃烧","file":"02_fire.wav","icon":"fire","loop":true,"gain":0.25},
 {"id":3,"name_zh":"海浪","file":"03_ocean.wav","icon":"ocean","loop":true,"gain":0.30},
 {"id":4,"name_zh":"夜间列车","file":"04_train.wav","icon":"train","loop":true,"gain":0.25},
 {"id":5,"name_zh":"森林","file":"05_forest.wav","icon":"forest","loop":true,"gain":0.25},
 {"id":6,"name_zh":"风扇","file":"06_fan.wav","icon":"fan","loop":true,"gain":0.25},
 {"id":7,"name_zh":"白噪音","generator":"white_noise","gain":0.15},
 {"id":8,"name_zh":"粉红噪音","generator":"pink_noise","gain":0.15},
 {"id":9,"name_zh":"棕噪音","generator":"brown_noise","gain":0.15}
]}
```

### 6.3 `synth/presets.json`

```json
{"version":1,"presets":[
 {"id":1,"name_zh":"雨夜小屋","seed":2201,"layers":[{"source_id":1,"gain":0.65},{"generator":"brown_noise","gain":0.20}],"master_gain":0.25,"limiter":true},
 {"id":2,"name_zh":"深夜列车","seed":2202,"layers":[{"source_id":4,"gain":0.45},{"generator":"pink_noise","gain":0.12}],"master_gain":0.25,"limiter":true}
]}
```

后续可加 `modulation`（慢变音量、随机事件间隔、滤波参数），仅采用声明式 JSON，不执行下载的脚本或二进制。对每条音轨设 0..1 增益、限幅/饱和、主音量；不允许无限循环创建任务。P0 两轨、P1 三轨、四轨须实测。自定义预设保存为新 ID，不擅自覆盖默认预设。

### 6.4 `config/settings.json`

```json
{"version":1,"brightness_pct":60,"dim_after_sec":60,"screen_off_after_sec":120,"motion_wake":true,"key_wake":true,"sleep_minutes":0,"fade_out_sec":10,"startup_autoplay":false,"volume_pct":15,"offline_wifi":false,"bluetooth":false,"key_sound":false,"rgb_led":false}
```

定时可选 15、30、45、60、90、120 分或不限时；单次播放计时、单调时钟计算，断网期间继续计时；自动熄屏不等于停止播放。录音不应用播放睡眠计时。设置可迁移，秘密不得进入配置。

## 7. 音频引擎和网络

统一 `AudioEngine`，禁止每个模块各自初始化 I2S。使用一个播放/录音资源所有者，UI 仅投递事件；状态机 `IDLE / CONNECTING / BUFFERING / PLAYING / PAUSED / RECORDING / SAVING / STOPPING / ERROR`。音频线程优先级高于 UI，SD 写入和网络接收有界缓冲，UI 不阻塞音频。切换时停止旧任务、等待确认、释放 decoder/socket/DMA/文件，再启动新源；超时可安全复位音频模块而非无限等待。设置所有权和锁顺序，不能在 ISR 中读 SD 或分配堆。

建议 ESP-IDF 5.5.5 原生作为第一候选：复用已有板级驱动、espp 或 ESP-IDF ES8311 示例、minimp3、FatFS、esp_http_client、NVS；如果现有 ADV 基线是 Arduino/PlatformIO 且网络解码已验证，可选它作为唯一主框架，锁定依赖，避免为了“原生”重写工作正常的底层。ESP8266Audio 是 Arduino 库，不能假装原生 IDF 可直接编译；如采用 Arduino 组件，检查 IDF 版本匹配，不安装第二套重复驱动。选择理由写入 `docs/ARCHITECTURE.md`。

### 7.1 网络电台

1. P0 先验证直接 MP3 HTTP(S) 音频流、ICY metadata 跳过处理、有限重定向、分块传输、断线重连、缓冲不足静音、超时取消、音量淡入。优先 HTTPS，验证证书，不能通过关闭 TLS 验证来省 RAM；校时失败给中文提示。仅在用户明确允许时播放公开 HTTP 源（无密码、无敏感数据）。
2. P1 再评估 AAC-LC、M3U/PLS 解析；HLS/M3U8、AAC+ SBR、Radiko 私有协议不属于 P0；无法播放时明确提示“不支持此音频格式”。不绕过地区限制、认证、DRM 或付费限制。可选用户自有 Linux 中继仅处理用户有权接收的流，不是基础依赖。
3. 在开发电脑用 [Radio Browser](https://docs.radio-browser.info/) 查询 `countrycode` CN/JP、`name`、`url_resolved`、`codec`、`hls`、`lastcheckok`，再核对电台官网。使用 API 约定的 User-Agent，限制请求速率，处理过期或无效记录。日本 Radiko [官方](https://radiko.jp/) 与 [NHK 广播](https://www.nhk.or.jp/radio/) 是核对入口，不代表直接音频流。优先测试用户实际在日本可达的公开源。
4. PC 使用 `ffprobe -v error -show_entries stream=codec_name,sample_rate,channels -of json "$URL"`（以 `timeout 20s` 限制）核实音频，然后设备播放至少15分钟。记录日期、原始/解析 URL、地区、codec、码率、HLS、连接结果，不记录带私密 token 的 URL；失败条目保持禁用。至少一个中国电台、一个日本电台是期望验收项；若合法直连不存在，报告阻塞并交付可工作的其他公开电台，不伪造成功。
5. 只缓存电台名称、频率、编号、收藏；不显示曲名、封面、不做在线电台搜索 UI。网络信号图标表示 Wi-Fi，不是 FM 信号强度。

### 7.2 离线声音和默认素材

标准格式 16kHz、16bit、单声道 PCM WAV；高采样率仅经测试启用。每分钟 1.92MB，6段×5分钟约57.6MB；按标称2GB卡预留10%与约5MB配置后，约可再录15小时（实际容量、文件系统开销为准）。循环采用预处理接缝或短交叉淡化；播放以固定块读 SD，不把整个文件读进 RAM。优先选择 CC0 的雨、柴火、海浪、列车、森林、风扇，按 [Leminno manifest](https://github.com/Leminno-org/ambient-sounds-library/blob/main/manifest.json) 中实际发布 URL 逐条下载、SHA256 校验、试听，缺项从 Freesound 合法下载。区分真实录音和程序合成素材，禁止杜撰下载链接、授权或伪装成真实录音。

PC 预转换示例（对已下载、授权确认的素材执行）：

```bash
ffmpeg -hide_banner -i source.wav -vn -ac 1 -ar 16000 -c:a pcm_s16le -t 300 output.wav
ffprobe -v error -show_streams output.wav
sha256sum source.wav output.wav
```

保持动态范围、先测响度和峰值，再适度归一化（如 -23 LUFS 目标、峰值留余量，避免对环境音过度压缩）；短音源不要强行拉长，循环由设备完成。每条素材登记作者、源 URL、许可证、原文件与转换后 SHA256、时长、格式。未下载素材不能显示为可用。白/粉/棕噪音用有界 PRNG + 简单滤波器实时生成，去 DC、限制振幅，滤波状态跨块保留，低默认音量。

### 7.3 录音机

单声道 16kHz/16bit WAV，I2S RX DMA→有界环形缓冲→SD 分块写入；采用流式录音，不把全段放进 RAM。文件 `REC_000001.tmp` 写标准 RIFF/WAVE PCM 头和 PCM，停止时更新 RIFF/data 长度、同步并重命名 `.wav`。周期同步策略在卡速率/功耗/数据丢失之间测量，异常断电恢复时检查实际文件长度与合法头，按完整采样截断并另存恢复文件；保留原文件直到恢复验证。无 RTC/未联网时用递增编号，不伪造日期。空间不足预警及停止阈值建议剩余10MB，检查写失败；低电量阈值根据实机校准。录音状态须明显，熄屏仍录音，唤醒显示实际时长，禁止偷偷录音或默认自动上传。电台音频不作为录音机输入。回放使用共享引擎；删除只针对确认的本地文件。

### 7.4 声音合成

固定16kHz PCM 运算，按 128–256 样本块合成，Q15 或其他轻量定点优先。每轨独立小缓冲，文件源统一采样率，随机源使用 seed；累加用32位或更宽，主增益和限幅后饱和成 int16，避免削波。先做一条 WAV + 一条算法噪音，再测两条 WAV；不同时启动多个 MP3 解码器。层数、缓冲、SD访问频率通过实际 CPU 占用、underrun、最大空闲块和音质决定。允许规则保存、恢复、禁用单轨，之后再支持随机雷声、慢变包络等；不引入 MIDI 或音乐编辑器。

## 8. 电源管理与资源预算

- 正常亮屏→静止且无键盘操作60秒调暗→120秒关闭 LCD 背光并按驱动能力 sleep display；姿态变化或按键恢复。使用加速度重力向量变化（例如初始 10–15°）和幅度阈值+连续2–3样本防抖，低频轮询，避免扬声器和桌面微振导致误触；阈值仅初始值，实机校准。不要只依据加速度绝对值，否则可能漏掉缓慢转动。
- 播放/录音中禁止 Deep Sleep；I2S 驱动 PM 锁和 DMA 时钟按 IDF 文档处理。先保证不掉音，再测试动态降频、Wi-Fi modem sleep。离线时关 Wi-Fi/BLE，不需要麦克风时停止 RX；关闭 RGB 和按键音。停止音频后释放资源，只有在唤醒线路实测可靠时才启用更深睡眠。
- 定时停止独立于 UI，最后10秒渐弱，停止并释放解码器，离线后关 Wi-Fi，可熄屏闲置；不声称能通过软件控制机械电源开关。音量、亮度设置只在改变时保存或延迟合并写入，不按秒写 Flash/SD。
- 记录每模式 `heap_caps_get_free_size(MALLOC_CAP_INTERNAL)`、`heap_caps_get_largest_free_block`、最小空闲堆、task stack high water、DMA/解码缓冲大小、音频欠载次数。预留阈值以实测为准；在 HTTPS 只有约7KB最大块的参考情况下禁止动态创建大画布。建议最低告警8KiB最大块、20KiB总可用堆作为初始目标，若参考架构无法达到应测出安全阈值并解释，不能假报通过。
- 8MB Flash 先查看原分区和启动方式；确定新固件大小及是否需要双 OTA 后设计分区。P0 不必强制 OTA，不能把其他项目的 3MB Huge APP 或合并镜像地址直接照搬。保留恢复路径、分区清单、构建 SHA256。

## 9. 推荐项目结构与实现接口

```text
pocket-radio-os/
  CMakeLists.txt / sdkconfig.defaults / partitions.csv   # 或唯一 PlatformIO 配置
  main/
    app_main.cpp
    board/          # LCD, key, I2C, IMU, battery, SD, ES8311
    ui/             # layout, draw, screens, zh_CN, font renderer
    audio/          # engine, i2s, decoder, volume, mixer, recorder
    radio/          # network source, station database, favorites
    ambient/        # local source, noise generators
    synth/          # rules, preset manager
    storage/        # safe config, recording index, path checks
    power/          # screen, motion, timers
  assets/i18n/zh_CN.json
  tools/            # font generator, pack_sd.py, check_streams.py, native UI render
  sd_payload/pocketradio/  # JSON模板、授权明确的素材
  tests/            # native unit tests, device integration checklist
  docs/ARCHITECTURE.md
  references/       # 外部参考仓库，不加入默认编译
  THIRD_PARTY_NOTICES.md
  PROGRESS.md
```

接口示意：`AudioEngine::startRadio(id) / startAmbient(id) / startPreset(id) / startRecord() / pause() / stop() / setVolume(pct) / status()`； `ContentStore::reload() / listStations() / listSounds() / savePreset()`； `PowerManager::onKey() / onMotion() / onAudioState() / setSleepTimer()`； `UI::dispatch(KeyEvent) / renderDirty()`。API 与实现可按现有代码调整，但所有权边界不可破坏。事件传递用 FreeRTOS 队列，进度/电量低频更新，音频 DMA 不依赖 UI 刷新。

## 10. 分阶段开发与实机验收

| 阶段 | 必须交付 | 验收 |
|---|---|---|
| 0 环境只读检查 | 工具版本、已有项目、硬件连接、参考仓库 commit、许可证、框架决策 | 不改旧项目；有明确构建命令和恢复方案 |
| 1 中文 UI / 板级 | 中文 UI、全局键盘与H帮助优先、Wi-Fi本机设置、SD初始化/检查、IMU读取 | 逐键实测；所有页面H有效；Wi-Fi扫描/密码/重连；2GB卡格式化、写读、重启；无卡启动；中文无缺字 |
| 2 本地音频 / 电源 | 共享音频引擎、WAV 环境音、三种噪音、定时熄屏/亮屏 | SD WAV循环≥30分钟；断网播放；耳机插拔自动硬件静音（低音量）；拿起亮屏不中断 |
| 3 录音 | WAV 流式写入、回放、暂停、恢复、空间不足处理 | ≥30分钟录音可用 ffprobe 读取；循环开始/停止20次；拔卡/断电恢复测试仅使用备份测试卡 |
| 4 网络电台 | MP3直连、证书、收藏、重连；实际电台清单 | 每个通过的台≥15分钟；连续播放≥2小时；断网重连；地区限制如实记录 |
| 5 声音合成 | 两轨混音、保存预设、规则验证 | 30分钟无欠载；保存重启一致；三/四轨仅有实测余量再加 |
| 6 集成 | 完整五功能、稳定性报告、中文说明、SD资源包、可复现固件 | 切换模式50次无持续内存下降；多小时音频；屏灭前后耗电实测；USB备份恢复步骤 |

实机测试指标与结果分开：显示预期/实际、通过/失败/未测。记录固件 SHA256、板型、卡容量、音量、亮度、Wi-Fi状态、堆最大块、实际电流或电池消耗。没有功耗仪就标明方法限制，不编造 mA 或续航。专用2GB卡获授权首次初始化；故障注入及损坏测试须先备份，不能破坏已有录音。升级验证必须保留SD内容。

## 11. AGY 配额优化 / 直接发给代理的启动提示词

> 请阅读本 Markdown 和同目录 UI 设计图，作为唯一需求基线。我的开发电脑已有 ESP32 工具链，不要重装、升级、全盘扫描或修改旧工程。现在先执行阶段0：在新项目目录只读审计开发环境、查已有 ADV 驱动与可复用项目、按第2节优先仓库下载并锁定 commit、记录许可证、选定一种构建框架，写出可执行构建计划和 `PROGRESS.md`。本阶段不刷机、不格式化SD、不修改已有固件。阶段1可按4.4对确认的专用2GB卡首次初始化（已授权）。完成后给出实际结果和阻塞，再按阶段1实现暖色深色中文 UI，所有固定界面文本必须中文并经过字库覆盖测试。严格保留五个功能，不引入额外功能。每次只执行一个阶段，复用现有源码，不重复做大规模研究，不伪造电台、耳机检测或实机测试结果。配额不足时先保存进度、具体文件、构建日志与下一条命令，不要反复重新读取全仓库。

阶段0本机安全探测可使用 `command -v idf.py pio git python3 ffmpeg ffprobe`、`idf.py --version`、`pio --version`、`ls /dev/ttyACM* /dev/ttyUSB*`、`git status`（仅用户选定目录）。串口或设备不存在时不要猜路径。读取原固件备份需要确认真实设备、flash安全状态、实际8MB容量、串口和用户授权；不默认擦除。编译与烧录分离。

## 12. 目前未解决事项

1. 未访问用户电脑；工具链实际版本、现有项目路径、用户已确认专用2GB卡，物理容量/格式需本机确认。
2. 已核查链接与公开文档，但未 clone、逐文件审计、编译或测试；第三方代码许可证及依赖需要锁定后复核。官方 UserDemo ADV 分支未成功打开。
3. 中国/日本候选电台真实直播地址、地区可达性、AAC/HLS 兼容性尚未验证；默认候选禁用。
4. 环境音素材链接入口已找到，实际音频尚未下载、试听或转码；不能称已准备可播放的资源包。
5. 原装耳机自动硬件静音支持（无需软件检测或输出模式）；BMI270 中断未连；两项均不可通过纯固件承诺超出硬件能力。
6. UI 是像素级设计稿；具体字体渲染、音量曲线、实际内存、混音并发、续航需要编译及实机验证。
