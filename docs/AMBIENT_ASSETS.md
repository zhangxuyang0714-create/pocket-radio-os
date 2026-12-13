# Ambient Audio Assets Specification & Verification Report

本文档记录 Pocket Radio OS 阶段 2 的 6 段 CC0 环境声音素材的获取、授权核查、音频处理流水线、与 `ffprobe` / `ffmpeg` 实测校验结果。

## 1. 复现脚本与处理流水线

- 脚本：`tools/fetch_ambient_assets.py`
- 缓存目录：`tools/ambient_cache/`（含原始下载文件、Leminno `manifest.json`、Wikimedia Commons API 元数据及 `ambient_build_report.json`）
- 输出目录：`sd_payload/pocketradio/ambient/`（总计 6 个文件，约 `7.65 MB`）
- 复现命令：
  ```bash
  python3 tools/fetch_ambient_assets.py
  ```

### 转码与循环处理参数
1. **原始校验**：
   - Leminno 清单（`https://raw.githubusercontent.com/Leminno-org/ambient-sounds-library/main/manifest.json`）条目逐条校验 `asset_sha256`，不匹配立即失败退出。
   - Wikimedia Commons 条目先通过 `commons.wikimedia.org/w/api.php` 核实 `LicenseShortName=CC0`、`Artist=Jidanni` 与 `sha1`，下载后校验 SHA1 与计算 SHA256。
2. **预处理与归一化**：
   - 使用 `~/.local/bin/ffmpeg`（v7.0.2）执行 `highpass=f=25` 去除 DC 直流偏移与超低频隆隆声，`aresample=16000:resampler=soxr` 转为 16kHz 单声道。
   - 采用**纯线性增益**（目标综合响度 `-23.0 LUFS`，硬性峰值上限 `-3.5 dBFS`，保留 `0.5 dB` 余量确保最终峰值不超过 `-3.0 dBFS`），**不使用动态压缩/强限幅**，完整保留自然动态范围。
   - 短音源保持自然时长，不强行拉长；`04_train.wav` 截取原录音闭门稳定行驶段（`30.0s–65.05s` → 输出 `35.001s`）；`05_forest.wav` 取前 `60.05s` → 输出 `60.000s`（`1,920,044` 字节，约 `1.92 MB`）。
3. **50ms 无缝循环交叉淡化**：
   - 在 16kHz 单声道流上截取前 50ms（`800` 样本），与尾部最后 50ms 进行等功率 `cos/sin`（`qsin`）交叉淡化拼接，随后以 `-map_metadata -1 -fflags +bitexact` 输出标准 44 字节头 `pcm_s16le` WAV。

## 2. 6 段素材完整登记与实测结果

| ID | 中文名 | 文件名 | 类别 | 作者 | 源 URL | 许可证 | 原文件 SHA256 | 转换后 SHA256 | 时长 | 字节数 | 增益 | 实测峰值 / 均值 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 1 (`rain-soft`) | 夜晚雨声 | `01_rain.wav` | 真实录音 | `barkenov` | https://freesound.org/people/barkenov/sounds/640655/ | CC0-1.0 | `bfd2eceddd04eeac960c5cdbada2da3b2c880d0382d2165f4fa35796bc173f7d` | `ce04f399dccf228c47077241fb28e64897c1287be5814be335c24e6a61be6daa` | `38.950s` | `1,246,444` | `+17.07 dB` | `-3.7 dBFS` / `-38.3 dB` |
| 2 (`fire-camp`) | 柴火燃烧 | `02_fire.wav` | 程序合成 | `Leminno original procedural sound design` | https://github.com/Leminno-org/ambient-sounds-library/releases/download/v0.4.0-preview/fire-camp.wav | CC0-1.0 | `85d9b68b2d4cd981202c781a23d12f1654efa7ddef9a09c4dcfb002735fce58a` | `2d9c531f2d4d9a35b0875d355854c71e308bba4e877ef43032e777aa09d58b29` | `23.950s` | `766,444` | `+5.85 dB` | `-7.8 dBFS` / `-22.3 dB` |
| 3 (`water-surf`) | 海浪 | `03_ocean.wav` | 程序合成 | `Leminno original procedural sound design` | https://github.com/Leminno-org/ambient-sounds-library/releases/download/v0.4.0-preview/water-surf.wav | CC0-1.0 | `618d58c9795ba1c443299b9b1adf3e0dd068c8f6c13e7a0bb2ceb5fb262c157a` | `c0c61b2c5b39ef165e0937abc060e68ba8b0953882a784497248768e1d836f1c` | `23.950s` | `766,444` | `+6.81 dB` | `-7.7 dBFS` / `-24.6 dB` |
| 4 (`File:Taiwan_railways_EP727_train_cars_sounds.ogg`) | 夜间列车 | `04_train.wav` | 真实录音 | `Jidanni` | https://commons.wikimedia.org/wiki/File:Taiwan_railways_EP727_train_cars_sounds.ogg | CC0-1.0 | `014f05f4424fcaa0c72899e40414d87d39c6fbe85bb79142f6df61548826c172` | `8241e915776c49782e7d9a19467a9faffc59d32f729a9ec16aaf7a3be6064174` | `35.001s` | `1,120,090` | `+7.21 dB` | `-6.9 dBFS` / `-19.7 dB` |
| 5 (`nature-forest-day`) | 森林 | `05_forest.wav` | 真实录音 | `Sadiquecat` | https://freesound.org/people/Sadiquecat/sounds/799439/ | CC0-1.0 | `919d755e9a8665c49ea5d2aac479513e49b9562dff35a7c8eb69a4d6d389166f` | `1e51a4fd5364048d4f80f73e771c37c6827e8814f220fed3042dd645af744cac` | `60.000s` | `1,920,044` | `+14.89 dB` | `-5.8 dBFS` / `-25.6 dB` |
| 6 (`home-air-conditioner`) | 风扇 | `06_fan.wav` | 真实录音 | `TimBahrij` | https://freesound.org/people/TimBahrij/sounds/234918/ | CC0-1.0 | `dbdf5a668ae6fff670af45f0e0eda20f55c2b98c95fba5e894fc74743a5f3f2d` | `2d41f4f5441b1ba99baf46f516325cc1a2a0a642cae778d82d30f6965dca9bb4` | `57.318s` | `1,834,220` | `+15.28 dB` | `-4.9 dBFS` / `-20.7 dB` |

## 3. 源下载镜像与补充校验说明

- Leminno 清单中真实录音条目的实际发行下载 URL：
  - `01_rain.wav`: `https://github.com/DNAABR/ambient-sounds-library/releases/download/v0.1.0-preview/rain-soft.wav`
  - `05_forest.wav`: `https://github.com/DNAABR/ambient-sounds-library/releases/download/v0.3.0-preview/nature-forest-day.wav`
  - `06_fan.wav`: `https://github.com/DNAABR/ambient-sounds-library/releases/download/v0.3.0-preview/home-air-conditioner.wav`（主选真实录音下载并校验通过，未触发 `home-ceiling-fan` 回退）
- Wikimedia Commons `04_train.wav` 下载 URL：
  - `https://upload.wikimedia.org/wikipedia/commons/8/83/Taiwan_railways_EP727_train_cars_sounds.ogg`
  - Wikimedia API 返回：`LicenseShortName=CC0`、`Artist=Jidanni`、`sha1=56eef1ed1c21721811bfb1494ad58b5f720608cd`、`size=1245095`、`duration=148.555s`。
- `ffprobe` 格式校验结果：全部 6 个文件均为 `codec_name=pcm_s16le`、`sample_rate=16000`、`channels=1`，循环接缝首尾单样本跳变归一化值（`loop_step_norm`）均 `< 0.01`。
