# Pocket Radio OS — 本地 Agent / 真机安全烧录与验收交接手册（LOCAL_AGENT_HANDOFF · RC2）

- 适用交付包：`pocket-radio-os-stage6-final-rc2.zip`
- 目标固件版本：`0.6.0-rc2`
- 项目状态：**`RC2 — READY FOR CONTROLLED HARDWARE VALIDATION`**

> **安全铁律（RC1 P1-03 + RC2 已固化至脚本）**：
> - 严禁执行 `erase_flash`；
> - 多串口存在时**必须**显式指定 `-p /dev/ttyACM0`（脚本拒绝自动猜测）；
> - 烧录前自动校验目标芯片为 `ESP32-S3` 且 Flash 容量为 `8MB`，并自动核验 `SHA256SUMS.txt`；
> - 自动读取设备 `0x8000` 实时分区表并与目标比对：
>   - 一致时默认**仅更新 App 分区（`0x10000`）**，不触碰 Bootloader、分区表和 NVS；
>   - **不一致时默认直接停止并报错**，绝不自动升级为三文件全写；仅在用户显式传入 `--full-write` 并交互输入 `yes` 授权后才允许修改 Bootloader（`0x0`）与分区表（`0x8000`）；
> - 默认先执行整片 8MB Flash 备份（`chmod 600`），并**强制核验备份文件大小严格等于 `8,388,608` 字节且通过 `sha256sum -c`** 后才允许继续写入（备份含 NVS Wi-Fi 凭据，**严禁上传或提交**）；
> - 所有写入前必须在设备验证通过后由用户交互输入 `yes` 授权。

## 1. 解压与全量 SHA-256 校验

```bash
unzip pocket-radio-os-stage6-final-rc2.zip -d pocket-radio-os-rc2
cd pocket-radio-os-rc2
sha256sum -c SHA256SUMS.txt
```

最终 RC2 烧录文件 SHA-256：

| Flash 偏移 | 文件路径 | 大小 | SHA-256 |
|---|---|---|---|
| `0x0` | `build/bootloader/bootloader.bin` | `20,832 B` | `cdd684f467899943b9b211f3b423a1d178a87eede688b0ac08c95d1eb5b2c7f1` |
| `0x8000` | `build/partition_table/partition-table.bin` | `3,072 B` | `fabcbebf733457e9706b46544b2a1cb9672a8e1ce626f5dc7d7e6fb4738d5b0e` |
| `0x10000` | `build/pocket-radio-os.bin` | `2,042,304 B` | `5823836ddf2863031f5ce61d7ff04b7cc1bc9260d849bf9de09fe1c71e43c95f` |

## 2. 安全同步 SD 卡资源（默认绝不覆盖已有 `stations.json` 与用户配置）

先将 microSD 卡挂载至本地电脑（例如 `/media/$USER/SDCARD`），运行安全同步模式：

```bash
# 默认模式：先备份已有 wifi.json / favorites.json / stations.json / presets.json，
# 绝不覆盖已有 stations.json、wifi.json、favorites.json、presets.json 或 recordings/
./tools/local_flash_and_backup.sh --sync-sd /media/$USER/SDCARD

# 如需保留用户自定义电台并安全合并新增默认电台：
./tools/local_flash_and_backup.sh --sync-sd /media/$USER/SDCARD --merge-stations

# 仅在明确希望替换 stations.json 时（仍先备份并要求交互输入 yes 确认）：
./tools/local_flash_and_backup.sh --sync-sd /media/$USER/SDCARD --overwrite-stations
```

## 3. 安全烧录 RC2 固件

```bash
# 推荐默认流程（先校验 SHA-256、识别 ESP32-S3 + 8MB、比对分区表、备份 8MB 并核验大小与 SHA-256、交互输入 yes 授权，仅刷写 0x10000 App）：
./tools/local_flash_and_backup.sh -p /dev/ttyACM0

# 若设备分区表与目标不一致且用户已明确确认需要重写 Bootloader 与分区表：
./tools/local_flash_and_backup.sh -p /dev/ttyACM0 --full-write
```

### 一键回滚至 Stage 3 审计基线

```bash
./tools/local_flash_and_backup.sh -p /dev/ttyACM0 --rollback-stage3
```

## 4. 本地串口自动验收（RC2 协议完全对齐 `main/app_main.cpp`）

烧录完成并重启设备后，运行本地自动验收脚本（依赖 `pyserial`）：

```bash
# 离线全链路验收（Stage 1 状态/版本/堆、SD、Stage 2 环境音、Stage 3 录音新建文件、Stage 4 电台列表、Stage 5 合成器与增益）
python3 tools/local_hw_verify.py --port /dev/ttyACM0 --expected-version 0.6.0-rc2

# 已配置 Wi-Fi 后追加实时网络电台流媒体播放验证（默认 ID 8；可选 --radio-id 12 测试 HTTPS SomaFM）：
python3 tools/local_hw_verify.py --port /dev/ttyACM0 --expected-version 0.6.0-rc2 --with-radio-live --radio-id 8
```

脚本严格校验：
- 仅使用正式固件 `handle_serial_cmd()` 存在的命令（`pr_status`、`pr_sd_info`、`pr_audio_play 1`、`pr_audio_status`、`pr_audio_stop`、`pr_rec_ls`、`pr_rec_start`、`pr_rec_status`、`pr_rec_stop`、`pr_radio_ls`、`pr_radio_play`、`pr_radio_status`、`pr_radio_stop`、`pr_synth_ls`、`pr_synth_play 1`、`pr_synth_gain 0 80`、`pr_synth_status`、`pr_synth_stop`），不包含不存在的 `help` 命令；
- 校验 `fw_ver=0.6.0-rc2`、`app_sha` 格式、`heap_free` / `heap_largest` / `heap_min`（缺失任何必填字段直接 `FAIL`）；
- 显式检查 `ok=1`（`ok=0` 直接 `FAIL`）；
- 所有异步状态切换均采用有截止时间的状态轮询，按 `AudioState` 枚举核对实际状态、活跃 ID、录音新增文件（绝不将已有旧录音文件计为成功）、电台采样率/码率/错误字段及合成器轨道增益；
- 任意检查项 `FAIL` 时进程返回非零退出码 `1`，并在 `hw_verify_out/` 生成 Markdown 与 JSON 验收报告。

## 5. 实体硬件人工验收清单（不可由串口脚本替代）

1. **LCD 与中文显示**：检查 `240×135` 屏幕方向、无乱码/缺字、电池页面电压与百分比显示。
2. **环境音外放**：确认实际听感与页面显示曲目一致（云端仓库不含真实环境音 `.wav` 素材，需结合用户 SD 卡上的实际 `.wav` 文件听测）。
3. **录音机实机闭环**：对着麦克风说话 3–5 秒，停止后确认生成新 `.wav` 文件并可正常回放听到人声，确认二次确认删除有效。
4. **网络电台与合成器**：确认 Wi-Fi 播放流畅、切台与停止无爆音/卡死、合成器三轨混音实时调节可闻变化。
5. **异常恢复**：在录音或电台播放中尝试切模式/停止，确认无重启、无 Panic、剩余内部堆健康。
