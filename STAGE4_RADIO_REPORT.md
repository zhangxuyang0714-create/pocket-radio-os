# Pocket Radio OS — Stage 4 网络电台开发与验证报告（STAGE4_RADIO_REPORT）

- 对应阶段：Stage 4（网络电台）
- 最高验证等级：`BUILD_PASS` / `HOST_TEST_PASS` / `MOCK_TEST_PASS` / `EMULATOR_PASS`（实体机 Wi-Fi 外放为 `HARDWARE_PENDING`）

## 1. 架构与核心实现

### 1.1 解码与协议层（`main/radio/`）
- **MP3 解码器**：引入 CC0 1.0 Public Domain 许可的 `minimp3` 单头文件（`main/third_party/minimp3/minimp3.h`，SHA-256 `eb4b44812cfe77a358aa1820462cc877473a8d97206009ebecd18b60a123875a`），启用 `MINIMP3_ONLY_MP3` 裁剪无关编码格式，零额外堆分配。
- **有界流式缓冲与 ICY 解析（`icy_mp3_decoder.h/.cpp`）**：
  - `ByteRingBuffer`：严格有界环形字节缓冲（固件运行时按需分配 `16 KiB` 堆缓冲，停止电台即释放，适配无 PSRAM 环境）。
  - `IcyStripper`：严格按 HTTP 响应头 `icy-metaint` 字节步进剥离内联 ICY 元数据，解析 `StreamTitle='...'` 且防止元数据包污染 MP3 比特流。
  - `Mp3StreamDecoder`：流式同步与帧解码，遇到损坏字节自动重同步并统计 `skips`。
  - `is_supported_radio_content_type()`：仅放行 `audio/mpeg` / `audio/mp3` / `application/octet-stream` 等兼容 MP3 MIME，明确拒绝 `audio/aacp` / `text/html` 等不支持流类型。
- **台标与收藏存储（`station_store.h/.cpp`）**：
  - 保留 7 个区域占位电台（`enabled=false`，避免失效链接），新增 6 个云端实测可用的公共 MP3 电台（ID `8`~`13`）；
  - 支持从 `/sd/pocketradio/radio/stations.json` 加载自定义列表；
  - 支持 10 个收藏槽位（`0`~`9`），保存 `/sd/pocketradio/radio/favorites.json` 采用 `.tmp -> fsync -> .bak -> rename` 原子写入。

### 1.2 单一所有者 `AudioEngine` 扩展（`main/audio/audio_engine.h/.cpp`）
- 新增 `SourceKind::Radio`，音频硬件 I2S / ES8311 仍由 `AudioEngine` 独占控制。
- **按需网络任务**：仅在启动网络电台时创建 `radio_net_task`（栈 `6144 B`），停止后回收任务与 `16 KiB` 环形缓冲。
- **TLS 证书校验**：HTTPS 电台使用 `esp_http_client` + `esp_crt_bundle_attach`，**未禁用证书校验**。
- **自动重连**：断流后最多自动重连 3 次（指数退避），超限后安全停止并向 UI 上报真实错误状态。
- **动态采样率**：根据首帧解码出的 `sample_rate`（如 44100 Hz / 48000 Hz / 32000 Hz）动态重配 I2S TX 时钟。

### 1.3 UI 与串口命令
- **UI（`main/ui/screens_radio.cpp`）**：支持 FM 刻度调谐视图与列表视图切换，状态展示严格读取 `AudioEngine` 权威播放快照（区分光标选中、缓冲连接中、实际播放中、失败报错），支持 `Space`/`OK`/`Left`/`Right`/`Up`/`Down`/`Back`、收藏与数字键 `0`~`9` 快速切台。
- **串口 CLI（`main/app_main.cpp`）**：新增 `pr_radio_list`、`pr_radio_play <id>`、`pr_radio_stop`、`pr_radio_status`、`pr_radio_fav <slot> <id>`。

## 2. 云端实测公网 MP3 电台清单（2026-12-09 探测）

经 `tools/check_streams.py` 实测可达且返回有效 MP3 帧的内置电台：

| ID | 名称 | 地区 | 虚拟频点 | URL | 实测格式 |
|---|---|---|---|---|---|
| 8 | 樱花爵士 | 日本 | 88.5 | `http://kathy.torontocast.com:3330/stream/1/?esPlayer&cb=82181.mp3` | MP3 44.1 kHz 2ch 128 kbps |
| 9 | 幻想乡电台 | 日本 | 91.2 | `https://stream.gensokyoradio.net/3` | MP3 44.1 kHz 2ch 256 kbps |
| 10 | 雨声轻音乐 | 中国 | 93.6 | `https://stream.zeno.fm/689zc32y4x8uv` | MP3 44.1 kHz 2ch 128 kbps |
| 11 | 德云相声台 | 中国 | 96.8 | `https://stream.zeno.fm/yqawwmweq8mtv` | MP3 44.1 kHz 2ch 128 kbps |
| 12 | 律动沙拉 | 国际 | 99.4 | `https://ice1.somafm.com/groovesalad-128-mp3` | MP3 44.1 kHz 2ch 128 kbps |
| 13 | 氛围深空 | 国际 | 105.2 | `https://ice1.somafm.com/dronezone-128-mp3` | MP3 44.1 kHz 2ch 128 kbps |

对 ID 12（SomaFM Groove Salad）实际拉取 `49,152 B` 实时流并通过固件 `Mp3StreamDecoder` 解码输出 `sim/evidence/audio/radio_decoded_real_public.wav`：
- 解码帧数：`115` 帧，采样率 `44100 Hz`，时长 `3.004 s`
- 声学指标：峰值 `19998`，RMS `-16.72 dBFS`，`hard_clip_runs = 0`（无削波失真）

## 3. 本地可控 HTTP 测试服务器故障矩阵验证（`MOCK_TEST_PASS`）

使用 `tests/radio_mock_server.py` + `sim/run_cloud_suite.py` 验证 9 个场景：

| 场景 | 预期行为 | 实测结果 | 状态 |
|---|---|---|---|
| `/normal` | 完整解码 660 Hz MP3 流 | `frames=78, samples=89856, skips=0, rate=44100, duration=2.038s, dominant_hz=659.5, hard_clip_runs=0` | `MOCK_TEST_PASS` |
| `/icy` | 剥离 `icy-metaint=4096` 并提取歌名 | `frames=78, skips=0, icy_title="Night Jazz - Test Track"` | `MOCK_TEST_PASS` |
| `/drop_once` | 首次连接断流后重连恢复 | `first=4096B`, 重连后 `24576B` 完整接收 | `MOCK_TEST_PASS` |
| `/truncated` | 截断流不崩溃、输出有效帧 | `frames=7, samples=8064, skips=0` | `MOCK_TEST_PASS` |
| `/corrupt` | 损坏字节自动重同步不崩溃 | `frames=55, samples=63360, skips=4` | `MOCK_TEST_PASS` |
| `/slow_timeout` | 慢响应超时可控退出 | `1.0s` 准时超时返回 | `MOCK_TEST_PASS` |
| `/bad_type` | 拒绝非 MP3 MIME (`audio/aacp`) | 校验函数明确拒绝 | `MOCK_TEST_PASS` |
| `/err404` & `/err500` | HTTP 404/500 错误安全处理 | 识别状态码 `[404, 500]` 并报错 | `MOCK_TEST_PASS` |

## 4. 审计中发现并修复的真实缺陷（`AUDIT-S4-01`）

- **问题现象**：初版 `Mp3StreamDecoder::decode_next()` 仅检查 `in_len_ >= 128` 即调用 `mp3dec_decode_frame()`。当网络以 `512 B` 块喂入时，`minimp3` 在首帧同步阶段缺乏足够的多帧前瞻字节，导致 `/normal` 仅解出 7 帧并跳帧 71 次。
- **根因修复**：改为非 EOF 时要求 `in_len_ >= 2048` 才执行解码，并在流结束（`flush = true`）时降为 `>= 128` 冲刷尾帧（同步更新 `main/radio/icy_mp3_decoder.h/.cpp`、`main/audio/audio_engine.cpp` 与 `sim/virtual_cardputer.cpp`）。
- **验证效果**：修复后 `/normal` 与 `/icy` 均恢复为 **78 帧、0 跳帧、2.038 s 精确时长**，并已重新编译进最终 ESP32-S3 固件（`pocket-radio-os.bin` SHA-256 `e667b7aab9e2a6cfc19540893625a0076b89e0b24f5d8583177644f6783d6520`）。
