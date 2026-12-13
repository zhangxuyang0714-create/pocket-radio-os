# Pocket Radio OS 硬件只读检查与原机 Flash 备份记录

- **备份日期**：2026-12-08
- **目标串口**：`/dev/ttyACM0`
- **操作性质**：纯只读检查与整片 Flash 备份（未执行任何擦除、写入或 eFuse 烧录操作）
- **工具版本**：`esptool v5.6.0`（`~/.local/bin/esptool`）

## 1. 设备摘要

| 项目 | 值 |
| --- | --- |
| USB VID / PID | `303a` / `1001`（Espressif USB_JTAG_serial_debug_unit） |
| USB 序列号（`ID_SERIAL_SHORT`） | `xx:xx:xx:xx:xx:xx` |
| 设备节点权限 | `crw-rw-rw- 1 root dialout 166, 0 /dev/ttyACM0` |
| 芯片型号与版本 | `ESP32-S3 (QFN56) (revision v0.2)`，Chip ID `9` |
| 芯片特性 | Wi-Fi, BT 5 (LE), Dual Core + LP Core, 240MHz, Embedded Flash 8MB (GD), 40MHz Crystal, USB-Serial/JTAG |
| MAC 地址 | `xx:xx:xx:xx:xx:xx` |
| Flash 厂商 / 型号 | Manufacturer `c8`（GigaDevice），Device `4017` |
| Flash 容量与模式 | `8MB`（`0x800000` 字节），eFuse 配置为 `quad`（4 data lines）、`3.3V` |
| Secure Boot 状态 | `Disabled` |
| Flash Encryption 状态 | `Disabled`（`SPI_BOOT_CRYPT_CNT: 0x0`，`Flags: 0x00000000`） |
| eFuse 密钥槽（`BLOCK_KEY0`–`5`） | 均为 `USER/EMPTY` |

## 2. 执行命令与关键输出摘要

### 2.1 核验串口身份

```bash
udevadm info -q property -n /dev/ttyACM0
ls -l /dev/ttyACM0
```

关键输出摘要：
- `ID_VENDOR_ID=303a`
- `ID_MODEL_ID=1001`
- `ID_SERIAL=Espressif_USB_JTAG_serial_debug_unit_xx:xx:xx:xx:xx:xx`
- `ID_SERIAL_SHORT=xx:xx:xx:xx:xx:xx`
- `DEVLINKS=/dev/serial/by-path/<USB_BY_PATH_1> /dev/serial/by-path/<USB_BY_PATH_2> /dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_xx:xx:xx:xx:xx:xx-if00`
- `crw-rw-rw- 1 root dialout 166, 0 Dec  8 20:32 /dev/ttyACM0`

### 2.2 准备备份目录

```bash
mkdir -p <WORKSPACE_DIR>/backups
```

### 2.3 只读探查芯片与安全状态

```bash
esptool --chip esp32s3 -p /dev/ttyACM0 --before no_reset --after no_reset chip-id
```

关键输出摘要：
- `Chip type: ESP32-S3 (QFN56) (revision v0.2)`
- `Features: Wi-Fi, BT 5 (LE), Dual Core + LP Core, 240MHz, Embedded Flash 8MB (GD)`
- `Crystal frequency: 40MHz`
- `USB mode: USB-Serial/JTAG`
- `MAC: xx:xx:xx:xx:xx:xx`

```bash
esptool --chip esp32s3 -p /dev/ttyACM0 --before no_reset --after no_reset flash-id
```

关键输出摘要：
- `Manufacturer: c8`
- `Device: 4017`
- `Detected flash size: 8MB`
- `Flash type set in eFuse: quad (4 data lines)`
- `Flash voltage set by eFuse: 3.3V`

```bash
esptool --chip esp32s3 -p /dev/ttyACM0 --before no_reset --after no_reset get-security-info
```

关键输出摘要：
- `Flags: 0x00000000 (0b0)`
- `BLOCK_KEY0` ~ `BLOCK_KEY5`: `USER/EMPTY`
- `Chip ID: 9`, `API Version: 0`
- `Secure Boot: Disabled`
- `Flash Encryption: Disabled`
- `SPI Boot Crypt Count (SPI_BOOT_CRYPT_CNT): 0x0`

> 提示：`esptool v5.6.0` 提示 `--before no_reset` / `--after no_reset` 选项名称已弃用，后续建议改用 `no-reset`。

### 2.4 完整备份 8MB Flash 并校验

```bash
esptool --chip esp32s3 -p /dev/ttyACM0 --before no_reset --after no_reset read-flash 0 0x800000 <WORKSPACE_DIR>/backups/flash-backup-2026-12-08-pre-pocketradio.bin
```

关键输出摘要：
- `Read 8388608 bytes from 0x00000000 in 39.2 seconds (1713.4 kbit/s) to '<WORKSPACE_DIR>/backups/flash-backup-2026-12-08-pre-pocketradio.bin'.`

```bash
esptool --chip esp32s3 -p /dev/ttyACM0 --before no_reset --after no_reset verify-flash 0 <WORKSPACE_DIR>/backups/flash-backup-2026-12-08-pre-pocketradio.bin
```

关键输出摘要：
- `Verifying 0x800000 (8388608) bytes at 0x00000000 in flash against '<WORKSPACE_DIR>/backups/flash-backup-2026-12-08-pre-pocketradio.bin'...`
- `Verification successful (digest matched).`

```bash
stat -c '%s' <WORKSPACE_DIR>/backups/flash-backup-2026-12-08-pre-pocketradio.bin
sha256sum <WORKSPACE_DIR>/backups/flash-backup-2026-12-08-pre-pocketradio.bin
```

关键输出摘要：
- 文件大小：`8388608` 字节（8 MiB）
- SHA256：`<LOCAL_BACKUP_SHA256>`

## 3. 备份文件信息

- **备份文件路径**：`<WORKSPACE_DIR>/backups/flash-backup-2026-12-08-pre-pocketradio.bin`
- **文件大小**：`8388608` 字节（`0x800000`）
- **SHA256**：`<LOCAL_BACKUP_SHA256>`
- **`verify-flash` 结果**：通过（`Verification successful (digest matched).`）

## 4. 原机固件回写恢复命令

> **警告：以下回写命令属于高风险固件刷写操作，需用户确认，不可自动执行。**
> 执行前请确认目标串口 `/dev/ttyACM0` 的 `ID_SERIAL_SHORT` 仍为 `xx:xx:xx:xx:xx:xx`，并核对备份文件 SHA256 为 `<LOCAL_BACKUP_SHA256>`。

若设备已处于下载模式（如通过 `BOOT` + `RESET` 进入），可使用（**需用户确认，不可自动执行**）：

```bash
esptool --chip esp32s3 -p /dev/ttyACM0 --before no-reset --after hard-reset write-flash 0x0 <WORKSPACE_DIR>/backups/flash-backup-2026-12-08-pre-pocketradio.bin
```

若需要由 `esptool` 自动触发复位进入下载模式（**需用户确认，不可自动执行**）：

```bash
esptool --chip esp32s3 -p /dev/ttyACM0 --before default-reset --after hard-reset write-flash 0x0 <WORKSPACE_DIR>/backups/flash-backup-2026-12-08-pre-pocketradio.bin
```
