# Pocket Radio OS 中文字库报告 (`FONT_REPORT.md`)

## 1. 字体来源与许可证

| 项目 | 值 |
|---|---|
| 字体名称 | Noto Sans CJK SC (`NotoSansSC-Regular.otf`) |
| 下载来源 | `https://raw.githubusercontent.com/notofonts/noto-cjk/main/Sans/SubsetOTF/SC/NotoSansSC-Regular.otf` |
| 本地缓存路径 | [NotoSansSC-Regular.otf](../tools/fontgen/cache/NotoSansSC-Regular.otf) |
| OTF SHA256 | `faa6c9df652116dde789d351359f3d7e5d2285a2b2a1f04a2d7244df706d5ea9` |
| 许可证 | SIL Open Font License 1.1 (OFL-1.1) |
| 许可证文件 | [LICENSE-OFL.txt](../assets/fonts/LICENSE-OFL.txt)（SHA256: `6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2`） |
| 许可证来源 | `https://raw.githubusercontent.com/notofonts/noto-cjk/main/Sans/LICENSE` |

---

## 2. 字符集范围与生成统计

字库生成脚本 [gen_font.py](../tools/fontgen/gen_font.py)（一键入口 [gen.sh](../tools/fontgen/gen.sh)）动态读取：
- [zh_CN.json](../assets/i18n/zh_CN.json)（`assets/i18n/*.json`）中的全部字符串值（共 `345` 个去重字符；若 `assets/i18n/*.json` 不存在则兼容回退到 [SPEC_V2.md](../docs/SPEC_V2.md) 第 5 节初始字典）；
- `sd_payload/pocketradio/**/*.json` 中的全部 `name_zh` 与 `region` 字段（共 `50` 个去重字符，含 GB2312 二级字“阪”）；
- 可打印 ASCII `0x20..0x7E`（`95` 字符）、常见中文标点与符号（去重合并共 `28` 字符，含 `，。！？；：“”‘’（）【】《》、—·…□／▶↑↓←→–`）；
- GB2312 一级汉字（`0xB0A1`–`0xD7FE` 解码得到 `3755` 字）：收录于 **S12** 和 **S16**；**S20** 仅收录 UI 字典 + `sd_payload` + ASCII + 标点符号以控制 Flash 占用。

### 各字号字形数与 Flash 占用

| 字号 | `line_height` | 字形数量 | 索引表占用 (`12B/字`) | 2bpp 位图占用 | 字号小计 (Bytes) |
|---|---|---|---|---|---|
| `S12` (12px) | `16 px` | `3,879` | `46,548 B` | `143,512 B` | `190,076 B` (185.62 KiB) |
| `S16` (16px) | `20 px` | `3,879` | `46,548 B` | `246,180 B` | `292,744 B` (285.88 KiB) |
| `S20` (20px) | `25 px` | `438` | `5,256 B` | `36,860 B` | `42,132 B` (41.14 KiB) |
| **合计** | — | **8,196** | **98,352 B** | **426,552 B** | **524,952 B (512.65 KiB)** |

> 注：以上全部数组均声明为 `const`（位于 [zh_font_data.c](../main/ui/font/zh_font_data.c)），链接至 Flash `.rodata` 段，**不整体复制到 SRAM**。

---

## 3. 位图格式、渲染实现与 `swapBytes` 约定

1. **2bpp 抗锯齿格式**：
   - 每个像素以 2 bit（灰度级 `0..3`）表示，行优先紧致打包（每字节 4 像素，MSB-first），每条字形记录精确包围盒 `width`、`height`、`x_offset`、`y_offset`、`advance` 与 24-bit `bitmap_data` 偏移，结构体固定 12 字节无填充。
   - 索引表按 `codepoint` 升序排列，运行时在 [zh_font.cpp](../main/ui/font/zh_font.cpp) 中通过二分查找定位字形。
2. **UTF-8 解码与缺字回退**：
   - `zh_font.cpp` 内置严格 UTF-8 解码器（拒绝过长编码、UTF-16 代理项 `0xD800..0xDFFF`、越界码点 `> U+10FFFF` 及孤立/截断序列），按 Unicode maximal-subpart 规则安全推进并替换为 `U+FFFD`，渲染为 `□` (`U+25A1`)；字库中缺失的合法码点同样回退为 `□`。
   - `has_glyph(cp, size)` 仅在码点实际存在于该字号索引表时返回 `true`（`U+FFFD` 返回 `false`）。
3. **截断与对齐**：
   - `measure()` 与 `draw()` 共用 `plan_layout()`，保证测量宽度与实际绘制宽度完全一致；支持 `Align::Left` / `Right` / `Center`；当 `max_width > 0` 且超宽时按完整 Unicode 字符截断并追加 `"…"`（`U+2026`）使总宽 `<= max_width`。
4. **M5GFX `swapBytes` 与 RGB565 约定**：
   - `zhfont::draw()` 契约中的 `uint16_t fg` 与 `uint16_t bg` 采用主机端标准小端 RGB565（`R5G6B5`：`0x18C2`、`0xEEF8`、`0xE56C` 等，与 `SPEC_V2.md` 第 4 节以及 `M5GFX` 的 `fillRect(x, y, w, h, uint16_t)` 一致）。
   - `M5GFX` 中 `gfx.pushImage(x, y, w, h, const uint16_t*)` 受 `_swapBytes`（默认 `false`，即把 `uint16_t*` 当作 `swap565_t*`）影响；为避免受调用方 `setSwapBytes()` 状态干扰且不修改 `gfx` 状态，`zh_font.cpp` 使用栈上条带缓冲 `lgfx::rgb565_t pix_buf[1024]`（2 KiB 栈空间，零堆分配）调用 `gfx.pushImage(..., pix_buf)`。`M5GFX` 内部 `create_pc<lgfx::rgb565_t>` 会自动按目标面板写深度（如 ST7789 SPI 的 `rgb565_2Byte` / `swap565_t` 或内存 `Sprite` 的 `rgb565_nonswapped`）完成字节序转换。
   - 绘制范围覆盖整个文本盒 `[start_x, start_x + total_width) × [y, y + line_height)`，将 `bg` 一并绘入字框内，支持无闪烁局部刷新。

---

## 4. 预览图（240×135 原生像素，2bpp 位图实测渲染）

以下预览图由 [gen_font.py](../tools/fontgen/gen_font.py) 直接使用生成的 2bpp 字模数据与暖色主题（`#191915` / `#E8DEC5` / `#E6AE60` / `#969384` / `#464238`）渲染生成，并已人工检查清晰度：

- 首页预览：[preview_home.png](../tools/fontgen/out/preview_home.png)
- 系统设置预览：[preview_settings.png](../tools/fontgen/out/preview_settings.png)
- 快捷键帮助预览：[preview_help.png](../tools/fontgen/out/preview_help.png)
- 覆盖清单与大小报告：[glyph_coverage.txt](../tools/fontgen/out/glyph_coverage.txt)、[font_size_report.json](../tools/fontgen/out/font_size_report.json)

---

## 5. 验证与测试结果

1. **生成器与硬性缺字校验**：
   - `./tools/fontgen/gen.sh` 退出码 `0`，`i18n` 与 `sd_payload` 在 `S12` / `S16` / `S20` 中缺字数为 `0`。
   - 缺字负向验证：向校验函数注入 `U+1F600` 时成功输出报错并以退出码 `1` 终止。
2. **ESP32-S3 C11 交叉编译校验**：
   - `xtensa-esp32s3-elf-gcc -std=c11 -Wall -Wextra -Werror -c main/ui/font/zh_font_data.c -o /dev/null` 通过（0 警告）。
3. **宿主 C++ 单元测试**（[test_font_host.cpp](../tools/fontgen/test_font_host.cpp)）：
   - `gcc -std=c11 -Wall -Wextra -Werror` 与 `g++ -std=c++17 -Wall -Wextra -Werror` 编译通过，运行输出 `ALL HOST FONT UNIT TESTS PASSED!`。
   - 覆盖验证项：三字号索引升序校验、`line_height()`（16/20/25）、`has_glyph()`（ASCII / GB2312 一级 / 级外字“阪”/ 缺字 `U+FFFD` 与 emoji）、空串与空指针、`measure()` 与 `draw()` 宽度一致、不透明背景覆盖绘制、`Align::Left/Right/Center`、`max_width` 截断与 `"…"` 追加、严格 UTF-8 非法序列回退为 `□`。
