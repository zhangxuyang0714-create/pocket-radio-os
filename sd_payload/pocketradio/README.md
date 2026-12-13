# Pocket Radio OS — 专用 2GB 存储卡

本卡为 **M5Stack Cardputer-ADV (`0.6.0-rc2`)** 专用内容与配置卡。

- **智能体 / 开发者必读完整规范**：[`AGENTS.md`](AGENTS.md)
  （包含：添加/测试网络 FM 规则、环境音 WAV 转码规则、合成预设与配置 Schema、56 键交互协议、串口 `pr_*` 自动化命令与安全红线）
- **网络电台清单**：`radio/stations.json`（仅支持直连 MP3，上限 32 条）
- **环境音清单与素材**：`ambient/library.json` 与同目录 `*.wav`（推荐 16 kHz / 单声道 / 16-bit PCM）
- **声音合成预设**：`synth/presets.json`
- **设备设置与录音**：`config/settings.json`、`recordings/`（用户数据，严禁覆盖）
