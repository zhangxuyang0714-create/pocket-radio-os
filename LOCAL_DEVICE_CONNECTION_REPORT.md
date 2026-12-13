# 本地实体设备连接能力验证报告（LOCAL_DEVICE_CONNECTION_REPORT）

**验证日期**：2026-12-09  
**目标硬件**：M5Stack Cardputer-ADV（ESP32-S3，USB 连接至用户本地 Linux 电脑，已进入刷机模式）  
**验证结论**：**无法连接（当前运行环境为 Google 云端隔离沙箱，无本地 USB/串口透传，且无用户本地浏览器 Web Serial/WebUSB 权限）**

---

## 1. 执行环境确认

| 检查项 | 实测结果 | 说明 |
|---|---|---|
| 实际执行环境 | **Google 云端隔离 Linux 沙箱虚拟机** | 非用户本地 Linux 电脑，亦非带本地 USB 桥接的代理环境 |
| 内核与架构 | `Linux ace 6.12.105+ #1 SMP Sat Sep 19 19:37:41 UTC 2026 x86_64 GNU/Linux` | 云端容器/沙箱内核 |
| 主机名 / 用户 / 工作目录 | `ace` / `spark` / `/working_dir/c_f4463703971d17c3/repo/pocket-radio-os` | 隔离工作目录 |
| 本地 USB 访问能力 | **不支持** | 无 `/dev/bus/usb`、无 `/sys/bus/usb/devices`、未安装 `lsusb` |
| 真实串口访问能力 | **不支持** | 无 `/dev/ttyACM*`、无 `/dev/ttyUSB*`、无 `/dev/serial/by-id/` |
| 浏览器 Web Serial / WebUSB 授权 | **不支持** | 当前 Agent 的浏览器工具运行在云端隔离浏览器中，无法访问用户本地 Linux 桌面上的 USB 外设，因此无法弹出用户本地浏览器的串口授权对话框 |
| 实体 ESP32-S3 识别结果 | **未识别 / 未执行 `esptool` 探测** | 严格遵循规则：在未确认串口对应用户实体设备前，不执行任何 `esptool` 串口探测命令 |
| 云端直接刷机与串口日志采集能力 | **不具备** | 必须由用户在本地 Linux 电脑端执行刷机与串口日志采集，或回传串口输出 |
| 沙箱内工具链（仅用于离线编译） | `ESP-IDF v5.5.3`、`xtensa-esp-elf-gcc 14.2.0`、`esptool.py v4.14.0` | 仅可离线构建与校验固件，无法直连物理板卡 |

---

## 2. 实际执行的只读检查命令与原始输出

所有检查均为**只读、非破坏性**命令，未执行任何擦除、写入、分区修改或串口发送操作：

```bash
uname -a
hostname
whoami && pwd
lsusb
ls -l /dev/ttyACM* /dev/ttyUSB* 2>&1
ls -l /dev/serial/by-id/ 2>&1
ls -la /dev/bus/usb 2>&1
ls -la /sys/bus/usb/devices 2>&1
```

原始输出如下：

```text
=== ENV CHECK ===
Linux ace 6.12.105+ #1 SMP Sat Sep 19 19:37:41 UTC 2026 x86_64 GNU/Linux
--- hostname ---
ace
--- whoami & pwd ---
spark
/working_dir/c_f4463703971d17c3/repo/pocket-radio-os
--- lsusb ---
lsusb: command not found
--- /dev/ttyACM* /dev/ttyUSB* ---
ls: cannot access '/dev/ttyACM*': No such file or directory
--- /dev/serial/by-id/ ---
ls: cannot access '/dev/serial/by-id/': No such file or directory
--- /dev/bus/usb ---
ls: cannot access '/dev/bus/usb': No such file or directory
--- /sys/bus/usb/devices ---
ls: cannot access '/sys/bus/usb/devices': No such file or directory
```

沙箱内 ESP-IDF 与 `esptool` 版本只读检查输出：

```text
ESP-IDF v5.5.3
esptool.py v4.14.0
xtensa-esp-elf-gcc (crosstool-NG esp-14.2.0_20251107) 14.2.0
```

---

## 3. 限制说明与可行替代方案

### 3.1 为什么无法直接连接
1. **架构隔离**：Gemini 网页端云端 Agent 的终端与文件系统运行在 Google 云端沙箱（`ace`）中，与用户本地 Linux 主机完全网络/硬件隔离，不存在 USB/IP 或本地串口设备节点挂载。
2. **浏览器权限隔离**：云端浏览器代理同样运行在云端环境中，并非运行于用户本地浏览器进程内，因此无法调用用户本机 Chrome/Chromium 的 Web Serial 或 WebUSB API 访问已插入本机的 Cardputer-ADV。

### 3.2 推荐的可行替代方案（用户本机执行）
在 **GPT-6.2 独立复审通过且用户决定刷机** 之后，请在用户本地 Linux 电脑执行以下非破坏性连接验证与增量刷机流程：

1. **确认 Cardputer-ADV 串口（ESP32-S3 USB-JTAG 通常为 `303a:1001`）**：
   ```bash
   lsusb | grep -i 303a
   ls -l /dev/serial/by-id/
   ```
2. **只读识别芯片与 Flash（兼容本机 `esptool v5.6.0` 与 `v4.x`）**：
   ```bash
   # 请将 PORT 替换为实际串口，例如 /dev/ttyACM0（切勿选错其他设备）
   PORT=/dev/ttyACM0
   esptool.py --chip esp32s3 -p "$PORT" chip_id
   esptool.py --chip esp32s3 -p "$PORT" flash_id
   ```
   > 若本机使用 `esptool v5.x` 提示子命令格式更新，可改用 `esptool --chip esp32s3 -p "$PORT" chip-id` 与 `flash-id`。
3. **增量刷写（不擦除整片 Flash、不格式化 SD 卡、保留 NVS Wi-Fi 凭据）**：
   见交付包内 `firmware_release/BUILD_AND_FLASH.md` 及 `STAGE3_HANDOFF_REPORT.md` 中的完整命令与偏移地址（`0x0`、`0x8000`、`0x10000`）。
4. **串口验收与日志回传**：
   刷写并复位后，在本机用 `115200 8N1` 打开串口（例如 `idf.py -p "$PORT" monitor` 或 `python3 -m serial.tools.miniterm "$PORT" 115200`），按 `STAGE3_TEST_REPORT.md` 中的真机清单依次执行 `pr_status`、`pr_codec_regs`、`pr_rec_start` / `pr_rec_stop` / `pr_rec_list` / `pr_rec_play` 等命令，将原始串口日志贴回对话供分析。
