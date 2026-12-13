# Third-Party Notices & Reference Audit

本文件记录阶段 0 已拉取并锁定 commit 的外部参考仓库（位于 `references/`，不加入本项目默认编译或 git 提交，commit 锁定于 `references/sources.lock`）。

| 目录 | 仓库 URL | 锁定 Commit | 许可证 | 构建框架 | 关键入口验证 | 计划使用的模块 | 修改 |
|---|---|---|---|---|---|---|---|
| `M5Cardputer` | https://github.com/m5stack/M5Cardputer | `bf64d3178ab43928fa02365fbe3937cec99716ad` | 仓库根无 `LICENSE` 文件（`library.properties` 声明 v1.1.1，依赖 `M5Unified,M5GFX,IRremote,LibSSH-ESP32`，`src/` 头文件未见 GPL） | Arduino (`library.properties` / `library.json`) | `src/utility/Keyboard/` 存在 | 仅参考 ADV TCA8418 键盘逻辑布局与键位映射 | 暂无 |
| `M5Unified` | https://github.com/m5stack/M5Unified | `fb20bf98cf73416bf15e004cd4b2237972900f7d` | MIT (`M5Unified/LICENSE`) | ESP-IDF (`CMakeLists.txt` + `idf_component.yml`) / Arduino | — | 参考 ADV 板级初始化、ES8311/BMI270 配置（阶段 1 按需决定是否引入组件） | 暂无 |
| `M5GFX` | https://github.com/m5stack/M5GFX | `504242a08f9f0518455596316cd83e92c66aeb10` | MIT (`M5GFX/LICENSE`)；字库另含独立授权（见下文） | ESP-IDF (`CMakeLists.txt` + `idf_component.yml`) / Arduino | `src/lgfx/Fonts/` | 作为 IDF 显示组件（ST7789V2 240×135 驱动与局部刷新） | 暂无 |
| `adv-player` | https://github.com/bigbag/cardputer_adv_player | `62ced25fad65c4f8ff3319e2d6d9f35489daf4f7` | MIT (`adv-player/LICENSE`)；内嵌 `lib/minimp3/minimp3.h` 为 CC0 1.0 Public Domain | PlatformIO (`platformio.ini`) | `src/audio_out.cpp`、`src/audio_dsp.cpp`、`lib/minimp3/minimp3.h` 均存在 | 参考 ES8311 I2S 输出、音量/任务生命周期；提取或复用 `minimp3` | 暂无 |
| `webradio` | https://github.com/halbeshuhn/Cardputer-WebRadio | `90be175345d80ae6b8315872ff214b165efa6a00` | MIT (`webradio/v3.4.0/LICENSE`) | Arduino / PlatformIO (`v3.4.0/`) | `v3.4.0/M5Cardputer_WebRadio/`、`v3.4.0/library-patch/` 均存在 | 参考网络电台重缓冲、音量淡入、断线容错逻辑（不直接采用 Arduino `ESP8266Audio`） | 暂无 |
| `webradio-sd` | https://github.com/wusiu/WebRadio_WuSiU_Cardputer_Adv | `5154d689dc34f6d40826c4aa312ff45ee079d65f` | MIT (`webradio-sd/LICENSE`) | Arduino (`src/M5Cardputer_WebRadio.ino`) | `src/CardWifiSetup.h`、`station_list.txt` 存在 | 仅参考列表/联网逻辑（`station_list.txt` 转换仅在 PC 进行） | 暂无 |
| `recorder-ref` | https://github.com/bluedskim/cardputer_adv_firmware | `50e4f36c0e6d73512c62e71f42aa7a2f117a63cf` | Apache-2.0 (`recorder-ref/LICENSE`) | PlatformIO (`platformio.ini`) | `src/apps/recorder/recorder_app.h`、`recorder_app.cpp` 存在 | 参考 WAV 流式录音头写入、停止保存与回放状态机 | 暂无 |
| `synth-ref` | https://github.com/chongjiazhen/cardputer-synth | `a999a6514c595d81c41e923e68886a5884dd206b` | MIT (`synth-ref/LICENSE`) | PlatformIO (`platformio.ini`) | `docs/design/architecture.md`、`docs/roadmap.md` 存在 | 参考轻量 DSP 混音、限幅与振荡器设计 | 暂无 |
| `catputer-ref` | https://github.com/m0rg0t/catputer | `769a21555525b0b4717e0d25806eae23f82b0e1f` | 代码 MIT (`catputer-ref/LICENSE`)；美术与声音资源 CC BY 4.0 (`catputer-ref/LICENSE-ASSETS.md`) | CMake (`CMakeLists.txt`) + PlatformIO (`firmware/platformio.ini`) | `firmware/`、`native/`、`tests/` 均存在 | 仅参考确定性 PRNG/seed/定时/原生测试架构；**禁止复制其美术与声音资源或猫咪 UI** | 暂无 |

## 额外核查说明
1. **`M5GFX` 内置字库授权**：
   - `M5GFX/src/lgfx/Fonts/efont/`（含 `lgfx_efont_cn.c` / `ja.c` / `kr.c` / `tw.c`）：遵循 `/efont/` BSD 3-Clause 风格授权（`M5GFX/src/lgfx/Fonts/efont/COPYRIGHT.txt`）。注意：本机实测记录（`<BASELINE_REPO>/FONT_METRICS.md`）显示 `efontCN` 缺部分汉字（如 `語`）且占用 213–551 KB Flash，阶段 1 优先按 SPEC_V2 第 5 节使用 Noto Sans CJK SC（OFL）离线生成子集位图并保留 OFL 授权。
   - `M5GFX/src/lgfx/Fonts/IPA/`：`IPA_Font_License_Agreement_v1.0.txt`。
   - `M5GFX/src/lgfx/Fonts/GFXFF/`：`license.txt`（BSD）。
2. **`m5stack/M5Cardputer-UserDemo` 分支探测**：
   - `git ls-remote --heads https://github.com/m5stack/M5Cardputer-UserDemo.git` 返回 `refs/heads/CardputerADV` (`9d7190317d49ff87fa98db345b049ed77c5a1780`) 与 `refs/heads/main` (`a897c5f2752003dba6d960b572f4c6ec8e71abea`)。尚未拉取或审计源码。

## 阶段 2 CC0 环境声音素材清单 (Ambient Audio Assets)

由 `tools/fetch_ambient_assets.py` 获取并校验原始校验值后，经 `~/.local/bin/ffmpeg` 7.0.2 统一转为 `16000 Hz / 16-bit / 单声道 PCM WAV (pcm_s16le)` 存入 `sd_payload/pocketradio/ambient/`（不随 git 仓库提交二进制 WAV，复现时运行脚本即可生成；完整处理与测量详情见 `docs/AMBIENT_ASSETS.md` 与 `sd_payload/pocketradio/licenses/credits.txt`）。

| ID | 中文名 | 文件名 | 类别 | 作者 | 源 URL | 许可证 | 原文件 SHA256 | 转换后 SHA256 | 时长 |
|---|---|---|---|---|---|---|---|---|---|
| 1 (`rain-soft`) | 夜晚雨声 | `01_rain.wav` | 真实录音 | `barkenov` | https://freesound.org/people/barkenov/sounds/640655/ （Leminno 清单镜像：`https://github.com/DNAABR/ambient-sounds-library/releases/download/v0.1.0-preview/rain-soft.wav`） | CC0-1.0 | `bfd2eceddd04eeac960c5cdbada2da3b2c880d0382d2165f4fa35796bc173f7d` | `ce04f399dccf228c47077241fb28e64897c1287be5814be335c24e6a61be6daa` | 38.950s |
| 2 (`fire-camp`) | 柴火燃烧 | `02_fire.wav` | 程序合成 | `Leminno original procedural sound design` | https://github.com/Leminno-org/ambient-sounds-library/releases/download/v0.4.0-preview/fire-camp.wav | CC0-1.0 | `85d9b68b2d4cd981202c781a23d12f1654efa7ddef9a09c4dcfb002735fce58a` | `2d9c531f2d4d9a35b0875d355854c71e308bba4e877ef43032e777aa09d58b29` | 23.950s |
| 3 (`water-surf`) | 海浪 | `03_ocean.wav` | 程序合成 | `Leminno original procedural sound design` | https://github.com/Leminno-org/ambient-sounds-library/releases/download/v0.4.0-preview/water-surf.wav | CC0-1.0 | `618d58c9795ba1c443299b9b1adf3e0dd068c8f6c13e7a0bb2ceb5fb262c157a` | `c0c61b2c5b39ef165e0937abc060e68ba8b0953882a784497248768e1d836f1c` | 23.950s |
| 4 (`Taiwan_railways_EP727_train_cars_sounds.ogg`) | 夜间列车 | `04_train.wav` | 真实录音 | `Jidanni` | https://commons.wikimedia.org/wiki/File:Taiwan_railways_EP727_train_cars_sounds.ogg | CC0-1.0 | `014f05f4424fcaa0c72899e40414d87d39c6fbe85bb79142f6df61548826c172`（Wikimedia SHA1：`56eef1ed1c21721811bfb1494ad58b5f720608cd`） | `8241e915776c49782e7d9a19467a9faffc59d32f729a9ec16aaf7a3be6064174` | 35.001s |
| 5 (`nature-forest-day`) | 森林 | `05_forest.wav` | 真实录音 | `Sadiquecat` | https://freesound.org/people/Sadiquecat/sounds/799439/ （Leminno 清单镜像：`https://github.com/DNAABR/ambient-sounds-library/releases/download/v0.3.0-preview/nature-forest-day.wav`） | CC0-1.0 | `919d755e9a8665c49ea5d2aac479513e49b9562dff35a7c8eb69a4d6d389166f` | `1e51a4fd5364048d4f80f73e771c37c6827e8814f220fed3042dd645af744cac` | 60.000s |
| 6 (`home-air-conditioner`) | 风扇 | `06_fan.wav` | 真实录音 | `TimBahrij` | https://freesound.org/people/TimBahrij/sounds/234918/ （Leminno 清单镜像：`https://github.com/DNAABR/ambient-sounds-library/releases/download/v0.3.0-preview/home-air-conditioner.wav`） | CC0-1.0 | `dbdf5a668ae6fff670af45f0e0eda20f55c2b98c95fba5e894fc74743a5f3f2d` | `2d41f4f5441b1ba99baf46f516325cc1a2a0a642cae778d82d30f6965dca9bb4` | 57.318s |
