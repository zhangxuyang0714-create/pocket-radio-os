# Pocket Radio OS — 已知问题、风险与真机验收边界（RC2）

- **当前状态**：**`RC2 — READY FOR CONTROLLED HARDWARE VALIDATION`**

## 1. 未验证与真机待测项（`HARDWARE_PENDING`）

1. **实体硬件尚未由云端直接测试**：云端沙箱无物理 USB 串口访问权限，所有云端测试结论均严格限定为 `HOST_TEST_PASS` / `MOCK_TEST_PASS` / `BUILD_PASS`。实体 M5Stack Cardputer-ADV 的外放、麦克风、ES8311/NS4150B、TCA8418 键盘、ST7789V2 LCD、Wi-Fi 射频与真实 microSD 卡 I/O 均待本地受控验收。
2. **真实环境音 WAV 素材未在云端仓库中验证**：仓库 `sd_payload/pocketradio/ambient/` 目录不包含大型第三方真实 `.wav` 环境音音频文件。`test_stage2_host.cpp` 仅对程序生成的合成 WAV 解码路径做了宿主验证，并在日志中明确标注 `NOT_VERIFIED: 0 real ambient WAV files present in sd_payload/pocketradio/ambient`。真实环境音素材播放需在实体机挂载含 `.wav` 素材的 SD 卡后进行听测验收。
3. **无 PSRAM 下的 TLS + MP3 堆峰值风险**：ESP32-S3FN8 无 PSRAM，静态 `DIRAM` 剩余 `199,705 B`（`41.57%` 已用）。连接 HTTPS 加密电台（mbedTLS）叠加 MP3 解码时需在真机运行 `local_hw_verify.py --with-radio-live --radio-id 12` 实测 `heap_free` 与 `heap_largest` 下限。

## 2. 已缓解的并发与存储风险（RC1 + RC2）

1. **网络电台阻塞停止与跨会话竞争（P0-01）**：已通过独立引用计数 `RadioSession`、`generation` ID、`SessionZombieGuard` 及 `2500 ms` HTTP 超时消除 UAF 与跨会话标志干扰。
2. **录音写入卡死与 SD 卸载并发冲突（P0-02 + RC2）**：写入任务停止超时后保留可恢复 `.tmp` 文件；RC2 进一步为 `sd::unmount()`、`sd::detect_and_mount()`、`sd::initialize_dedicated_card()`、`sd::run_storage_check()`、`pr_reboot`、`pr_put_begin` 与 `pr_sd_format_dedicated_2gb` 增加 `has_live_rec_zombie()` 守卫，防止在录音写入线程未退出时卸载 FATFS 或触发重启。
3. **不稳定电台无限重连（P1-01）**：已通过 `RadioReconnectPolicy` 限制连续失败次数、单会话总重连次数与稳定播放窗口。
4. **本地烧录与 SD 卡误操作风险（P1-03 + RC2）**：`tools/local_flash_and_backup.sh` 已固化多串口防误选、分区表不匹配默认停止、8MB 备份大小与 SHA-256 强制核验、默认不覆盖 `stations.json`、禁止 `erase_flash` 及强制 `yes` 授权。
