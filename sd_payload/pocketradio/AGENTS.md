# Pocket Radio OS — 设备与 SD 卡内容维护规则（智能体必读 / AGENTS.md）

> 本文档随设备存放于 microSD 卡根目录 `/sd/pocketradio/AGENTS.md`，面向人类与后续接管的 AI 智能体。所有字段名、限制值与串口协议均经当前固件源码与实机验证。

---

## 1. 设备硬件与固件基线

- **目标硬件**：M5Stack Cardputer-ADV（`ESP32-S3FN8`，240 MHz，**无 PSRAM**，8 MB 内置 Flash，可用内部 DRAM 约 340 KB，空载剩余堆约 `145–155 KB`）
- **屏幕与外设**：ST7789V2 `240×135` LCD（横屏 `rot=0`）、ES8311 + NS4150B 音频编解码/功放、TCA8418 I²C 键盘（`0x34`，56 键）、BMI270 六轴 IMU、2 GB 专用 SDSC FAT16 microSD 卡（挂在 `/sd`）
- **当前固件基线**：`0.6.0-rc2`（ESP-IDF v5.5.5，串口 `pr_status` 可查 `fw_ver` 与 `app_sha`）
- **Flash 分区表**：
  - `0x00000`：`bootloader.bin`
  - `0x08000`：`partition-table.bin`
  - `0x09000`：`nvs`（仅存 Wi-Fi 凭据等内部配置，**严禁将 Wi-Fi 密码写入 SD 卡或日志**）
  - `0x10000`：`factory` App 分区（`6 MB`）
- **固件与 SD 独立原则**：常规升级固件只增量写入 `0x10000`，**不擦除 NVS，也不格式化或覆盖 SD 卡用户内容**。

---

## 2. SD 卡目录结构（`/sd/pocketradio/`）

| 路径 | 用途 | 智能体权限 |
|---|---|---|
| `/sd/pocketradio/AGENTS.md` | 本规则手册（智能体入口） | 可更新同步 |
| `/sd/pocketradio/README.md` | 简洁索引与快速提示 | 可更新同步 |
| `/sd/pocketradio/radio/stations.json` | 网络电台（FM）列表 | 可按第 3 节增改 |
| `/sd/pocketradio/radio/favorites.json` | 收藏电台 ID 与 1–10 快捷槽位 | 禁止覆盖用户收藏 |
| `/sd/pocketradio/ambient/library.json` | 环境音（WAV / 内置噪音）清单 | 可按第 4 节增改 |
| `/sd/pocketradio/ambient/*.wav` | 环境音 PCM WAV 素材 | 可按第 4 节新增/替换 |
| `/sd/pocketradio/synth/presets.json` | 三轨声音合成自定义预设 | 可按第 5 节追加 |
| `/sd/pocketradio/config/settings.json` | 系统设置（5 秒防抖原子写入，含 `.bak`） | **禁止盲目覆盖** |
| `/sd/pocketradio/recordings/REC_*.wav` | 用户录音文件（16 kHz / 16-bit / 单声道） | **只读，禁止覆盖或删除** |
| `/sd/pocketradio/licenses/credits.txt` | 第三方字体与音频许可证声明 | 保留 |

---

## 3. 添加 / 修改网络电台（FM）规则

### 3.1 配置文件与严格字段（`radio/stations.json`）

- 最多加载 **`32` 条**，单文件须有效 UTF-8 JSON（≤ 32 KB）。
- **注意字段名差异**：`stations.json` 使用 **`"name"`**（不是 `"name_zh"`），频率字段为 **`"freq_mhz"`**！完整结构示例：

```json
{
  "version": 1,
  "stations": [
    {
      "id": 14,
      "name": "宝岛联播",
      "region": "中文",
      "group": "cn",
      "freq_mhz": 98.5,
      "url": "http://125.227.87.206:8000/FM98.5",
      "fallback_url": "",
      "enabled": true,
      "default_slot": 0,
      "note": "HTTP MP3 44.1kHz 64kbps"
    }
  ]
}
```

- **字段约束**（对应 `main/radio/station_store.cpp`）：
  - `id`（必填整数）：唯一正整数建议从 1 顺序递增（勿改动已有热台 ID）。
  - `name`（必填字符串）：建议 ≤ 6 个汉字，界面右侧展示区最大宽度 `114 px`。
  - `region` / `group`（字符串）：如 `"中国"` / `"中文"` / `"香港"` / `"关西"` / `"日本"` / `"国际"`。
  - `freq_mhz`（浮点数）：有效范围 **`60.0–120.0`**（用于屏幕调频刻度条渲染）。
  - `url`（字符串）：必须以 `http://` 或 `https://` 开头；若为空或非 HTTP(S)，即使 `enabled: true` 也会被判定为不可用。
  - `fallback_url`（字符串）：主源失败后的备选直连 MP3 URL，无则填 `""`。
  - `enabled`（布尔）：`true` 启用。
  - `default_slot`（整数）：`1–10` 绑定快捷数字键（**键盘 `0` 对应槽位 `10`**），`0` 表示不绑定数字快捷键，仅从列表或左右切台访问。

### 3.2 音频流与网络硬性约束（无 PSRAM，仅 `minimp3`）

1. **必须为直连 MP3 流（`audio/mpeg` 或 `audio/mp3`）**：
   - 固件使用 `minimp3` 解码单声道混音输出。
   - **不支持** HLS `.m3u8`、AAC/LC-AAC/HE-AAC、OGG、Opus、FLAC、WMA。
2. **码率与采样率建议**：`32–128 kbps` MP3，`22050 Hz` 或 `44100 Hz`（`320 kbps` 高码率在无 PSRAM 与跨境波动网络下更易欠载）。
3. **重连与缓冲区**：
   - 环形输入缓存：HTTP 为 `48 KB`（12×4 KB 分页），HTTPS 为 `32 KB`（8×4 KB 分页，OOM 回退 `16 KB`），最多跟随 `4` 次 HTTP 301/302 重定向，单次连接超时 `3500 ms`、流读取超时 `2400 ms`。
   - **已验证踩坑名单（禁止直接使用）**：
     - **`taiwan-radio.tw` / `43.254.16.40:8000`**：存在极低并发封顶，满员时会循环播报“您现在收听的电台人数已到达最大监听数量”语音；低上限 Shoutcast（如 `60.249.186.105:9000` 上限仅 32 人）同样不宜纳入。
     - **蜻蜓海外分发（`lhttp.qtfm.cn` / `lhttp-hw.qtfm.cn` / `lhttp.qingting.fm`，共解析至 `123.60.16.94`）**：在日本网络下连接常超时或仅 `0–3.2 KB/s`，**不要再把蜻蜓 URL 直接当作稳定源加入**；国内主流台（上海动感 101、上海新闻广播等）官方多为 `.m3u8`（AAC HLS），本机纯 MP3 解码器无法直接播 `.m3u8`，需局域网 `ffmpeg` 转推为 HTTP MP3 后再填内网地址。
4. **中文字符集约束**：
   - 固件内置离线点阵字库（`S12`/`S16` 已覆盖 `9,745` 字模：GB2312 一二级全集 + Big5 常用繁体 + JIS 一级汉字 + 平/片假名 + 音乐与标点符号，仍不包含极生僻全量 GBK）。新增电台名、地区名**建议先核对是否在字库覆盖范围内**（见仓库 `tools/fontgen/out/glyph_coverage.txt`），否则屏幕会显示缺字框 `□`。
5. **实机必检步骤（添加任意新台前执行）**：
   - 先发串口命令 `pr_radio_url <url>`，观察 `pr_radio_status` **至少连续播放 5 秒**，确认到达 `state=3` 且 `rebuf=0`、`reconn=0`、`err=-` 再正式写入 `stations.json`。
   - 上传 `stations.json` 后执行 `pr_reboot`（或在设备上进入“系统设置 → 重新加载内容”）即可生效，**无需重刷固件**。

---

## 4. 添加 / 修改环境音规则

### 4.1 两种接入方式（对应 `main/ambient/ambient_library.cpp`）

1. **方式 A（推荐）：写入 `ambient/library.json` 索引**
   - 文件大小上限 **`32 KB`**，总条目上限 **`32` 条**，须带 **`"version": 1`** 与 **`"sounds"`** 数组。
   - **注意字段名差异**：`library.json` 使用 **`"name_zh"`**（不是 `"name"`）！

```json
{
  "version": 1,
  "sounds": [
    {"id": 1, "name_zh": "夜晚雨声", "file": "01_rain.wav", "icon": "rain", "loop": true, "gain": 0.95},
    {"id": 7, "name_zh": "白噪音",   "generator": "white_noise", "gain": 0.55}
  ]
}
```

   - **字段约束**：
     - `id`：唯一正整数；`1–9` 对应数字快捷键，且可能被 `synth/presets.json` 的 `source_id` 引用，**勿随意修改 `1–9` 的原 ID**。
     - `file`：位于 `/sd/pocketradio/ambient/` 下的相对文件名（禁止 `/`、`\`、`..`、`:`）。
     - `generator`：内置算法噪音，仅支持 `"white_noise"`、`"pink_noise"`、`"brown_noise"`（无需 WAV，无卡也能播）。
     - `gain`：`0.0–1.0`（建议 WAV 为 `0.80–0.95`，内置噪音为 `0.55`）。
     - `loop`：布尔值，默认 `true`（首尾自动 50 ms 交叉淡化无爆音循环）。
2. **方式 B（免改 JSON）：直接放入 `.wav` 自动发现**
   - 将 `.wav` 文件放入 `/sd/pocketradio/ambient/`，只要文件名未出现在 `library.json` 中，固件扫描目录时会自动按字母序追加在末尾（类别显示“自定义”，默认 `gain=0.85`、`loop=true`，跳过 `._` / `.` 隐藏文件）。

### 4.2 `.wav` 文件硬性格式要求（`main/ambient/wav_source.cpp`）

- 必须为标准 **`RIFF` / `WAVE` 未压缩 PCM 16-bit（`pcm_s16le`）**：
  - 采样本位深：严格 **`16 bit`**（不支持 8/24/32-bit float、ADPCM、MP3-in-WAV）
  - 声道数：`1`（单声道）或 `2`（立体声，解码时自动取左右均值混为单声道）
  - 采样率范围：`8000–48000 Hz`
- **强烈推荐标准转换命令**（统一为 **`16000 Hz / 单声道 / 16-bit PCM`**，体积小、读卡稳定，且可直接被声音合成器复用）：

```bash
ffmpeg -y -i input.audio \
  -af "highpass=f=25,alimiter=limit=-3dB" \
  -ac 1 -ar 16000 -sample_fmt s16 -c:a pcm_s16le \
  output_ambient.wav
```

---

## 5. 声音合成预设、系统配置与录音规则

### 5.1 声音合成预设（`synth/presets.json`）

- 上限 **`16` 个预设**，每个预设最多 **3 个混音轨**，采样率固定 **`16000 Hz`**。
- **字段规范**（`main/synth/preset_store.cpp`）：优先推荐 `"name"`（固件同时兼容 `"name_zh"`），保存自定义预设时会原子覆盖写回 `synth/presets.json`：
  - 音轨 `layers` 每项可填 `"source_id"`（对应 `ambient/library.json` 中 **`WAV` 类型的 `id`**，不能引用噪音 ID）或 `"generator"`（`"white_noise"` / `"pink_noise"` / `"brown_noise"` / `"wind_mod"`）。
  - `"gain"` 可写 `0.0–1.0` 浮点或 `0–100` 百分比整数；`"master_gain"` 为 `0.10–1.00`；`"limiter"` 布尔（默认 `true`）。

### 5.2 系统设置（`config/settings.json`）

- 字段：`version`, `brightness_pct` (`10–100`), `dim_after_sec`, `screen_off_after_sec` (`0/60/120/300`), `motion_wake`, `key_wake`, `sleep_minutes` (`0/15/30/45/60/90/120`), `fade_out_sec` (`0/5/10/15`), `volume_pct` (`0–100`), `offline_wifi`。
- 设备修改任意设置后采用 5 秒防抖、`.tmp -> .bak -> settings.json` 原子轮换落盘，智能体不要在开机运行时直接粗暴覆盖该文件。

### 5.3 录音文件（`recordings/`）

- 命名格式：`REC_000001.wav`（`16000 Hz / 16-bit / 单声道`），异常断电残留 `.tmp` 会在下次启动自动扫描并补全 WAV 头恢复。
- **严禁直接删除用户录音**；若在设备上确认删除，必须先 `AudioEngine::stop_and_wait_idle()` 停止回放再 `unlink`。

---

## 6. 实体键盘与全局交互协议（56 键）

```text
`     1    2    3    4    5    6    7    8    9    0    -    =   删除(Del)
Tab   Q    W    E    R    T    Y    U    I    O    P    [    ]   \
Fn    Aa   A    S    D    F    G    H    J    K    L    ;↑   '   OK(Enter)
Ctrl  Opt  Alt  Z    X    C    V    B    N    M    ,←   .↓   /→  空格(Space)
```

- **全局固定快捷键**（所有页面统一由 `KeyRouter` 路由，**方向键 `; , . /` 无需按 `Fn`**）：
  - `H`：任意页面打开/关闭快捷键帮助（不中断录音或播放）
  - `-` / `=`：全局主音量减 / 加（步进 `5%`，支持长按连发）
  - `删除`：返回上一级（首页无操作；录音未保存禁止退出并提示；密码未提交两次确认 2.5s 内放弃）
  - `空格`：播放/暂停（录音中暂停/继续；录音待机时需用 `OK` 启动防误录）
  - `OK`：确认/进入（正在播当前电台或合成预设时再次按 `OK` 切换暂停/继续）
  - `1–5`（首页）：直接进入 5 大功能；`1–9、0`（内容/列表页）：选定并播放第 1–10 槽位
- **密码文本输入规则（Wi-Fi 密码 / 隐藏 SSID）**：
  - 字母、数字直接输入；`Aa` 切换/锁定大小写。
  - 占用键必须加 `Fn`：`Fn+H` (`h`/`H`)、`Fn+-` (`-` / 加`Aa`=`_`)、`Fn+=` (`=` / 加`Aa`=`+`)、`Fn+空格` (` `)、`Fn+删除` (退格)、`Fn+; , . /` (`; , . /` / 加`Aa`=`: < > ?`)；其余符号可用界面内“字符表”。
- **熄屏首按规则**：`H` 亮屏并开帮助；`-`/`=` 亮屏并调音量；其他任意键首按仅亮屏唤醒，防误触。

---

## 7. 智能体串口自动化与维护接口（USB-Serial-JTAG `115200`）

- **单会话串口铁律**：Linux 打开 `/dev/ttyACM*` 会短暂拉动 USB-JTAG 复位芯片。智能体**必须在同一个 `serial.Serial(port, 115200)` 会话内**设置 `dtr=False; rts=False`，循环查询 `pr_status` 直到看到 `@STATUS ... wifi=3`（约 5–9 秒），再连续执行所有操作，不要频繁开关串口！
- **常用串口调试命令**：
  - 系统与 UI 状态：`pr_status`、`pr_ui_status`、`pr_screen_off`
  - 按键注入（`row` `0..3`, `col` `0..13`）：`pr_key <row> <col> [pressed=1] [fn=0] [aa=0] [caps=0] [repeat=0]`
  - 电台：`pr_radio_ls`、`pr_radio_play <id>`、`pr_radio_url <url>`、`pr_radio_stop`、`pr_radio_status`
  - 环境音：`pr_audio_play <id>`、`pr_audio_pause`、`pr_audio_stop`、`pr_audio_status`
  - 录音与合成：`pr_rec_ls`、`pr_rec_status`、`pr_synth_ls`、`pr_synth_play <id>`、`pr_synth_gain <tr 0..2> <0..100>`、`pr_synth_stop`、`pr_synth_status`
  - SD 管理：`pr_sd_info`、`pr_sd_ls`、`pr_sd_check`、`pr_reboot`
- **免拔卡直接上传 SD 文件**（仓库工具）：

```bash
python3 tools/upload_sd_serial.py \
  --port /dev/ttyACM0 \
  --src sd_payload/pocketradio/radio/stations.json \
  --rel radio/stations.json
```

---

## 8. 安全红线（所有智能体必须遵守）

1. **严禁未经用户明确确认**执行 `pr_sd_format_dedicated_2gb`（格式化 SD）、`esptool erase-flash` 或刷写 Flash。
2. **严禁覆盖或删除** `/sd/pocketradio/recordings/`、用户 `favorites.json` 与 `config/settings.json`。
3. **严禁读取、打印、记录或上传** NVS 中的 Wi-Fi 密码或任何私人凭据（UI 调试状态也只允许返回字符长度 `arg=len`）。
4. 每次改动 `stations.json` / `ambient/library.json` / WAV 后，必须跑一次 `pr_sd_check` 与实机试播验证再汇报结果。
