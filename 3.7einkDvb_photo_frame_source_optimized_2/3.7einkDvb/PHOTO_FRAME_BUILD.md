# E6 3.7 六色电子相框固件（ESP32-C5）

本版本以鱼鹰 `devkit-hueleaf_base/examples/3.7einkDvb` 为基础，保留原厂 OTP6 六色图像转换、Wi-Fi 配网和浏览器端图片处理流程，应用侧改为相框模式。

## 功能

- 仅保留 Wi-Fi 配网、图片处理和设备图片库入口。
- 图片在浏览器中裁剪、调整并转换为 480×720 OTP6 点阵，MCU 不需要 JPEG/PNG 解码。
- 最多保存 5 张六色图片，保存在内部 Flash 的 `image_cache` 分区，不使用 TF 卡。
- 设备网页支持图片上传、文件名列表、显示和删除；图片库满后不会静默覆盖旧图片。
- BOOT 键（GPIO28）：双击打开图片列表；列表中单击下一张、长按 1 秒上一张、双击进入确认；确认窗口默认选中“确认”，单击切换、双击执行。
- PWRON：配置 1 秒开机阈值；运行时单击进入关机待确认状态，再长按 5 秒确认关机；无用户操作 5 分钟后自动关机。实际按键 IRQ 行为仍需在实机上验证。
- 本版本菜单状态变化采用整屏刷新。局部刷新驱动/波形未纳入本版本。

## 内部 Flash 容量

`partitions.csv` 保留原厂 1 MiB `image_cache` 分区。每张 OTP6 帧为 172,800 字节；每个图片槽预留 4 KiB 元数据扇区和 43 个数据扇区，共 180,224 字节。5 个槽共占 901,120 字节，可容纳 5 张完整图片。

图片库采用固定槽位。删除图片后可复用空槽；图片库满时需要先手动删除，不会覆盖已有图片。

## 编译与烧录

建议使用 ESP-IDF 5.5.x，并在 ESP-IDF 命令行环境中执行：

```bash
cd examples/3.7einkDvb
idf.py set-target esp32c5
idf.py build
idf.py -p COMx flash monitor
```

将 `COMx` 替换为实际串口号。工程已配置 ESP32-C5、4 MiB Flash 和项目内的 `partitions.csv`。

首次编译前应确认 ESP-IDF 环境已安装 ESP32-C5 对应工具链。不要使用 `idf.py erase-flash` 作为常规升级步骤；它会清空 Wi-Fi 凭据及内部图片库。

## 原厂固件文件说明

`firmware/3.7einkDvb_factory_0x0.bin` 是仓库内原有的鱼鹰出厂固件，未被本次修改，也不是相框固件。必须从本源码重新编译后再烧录，不能把该文件当作本版本测试固件。

## 当前验证边界

已进行网页 JavaScript 语法检查、OTP6 172,800 字节帧与 FNV 校验测试、菜单字形表检查及 C 源码括号/结构静态检查。当前交付环境没有 ESP-IDF 及 ESP32-C5 RISC-V 编译工具链，因此本次未完成 `idf.py build`，也没有生成可验证的新版烧录 BIN。上电、屏幕刷新、PMIC 按键时序和实际 Flash 写入仍需开发板实测。


## 图片库菜单刷新优化（2026-12-03）

- 进入图片库时刷新一次，列表固定显示，不再显示随按键变化的选中箭头。
- 列表浏览时，单击/长按只更新 RAM 中的选中序号，不触发屏幕刷新。
- 双击进入确认页时刷新一次，确认页显示当前选中的图片名称。
- 确认页单击只在 RAM 中切换“确认/取消”，不刷新屏幕；默认选中“确认”。
- 确认页底部提示“默认确认，单击切换，双击执行”。执行确认后仍使用原六色照片刷新流程。
- 因确认页不动态显示“确认/取消”的当前状态，请根据单击次数判断：进入确认页默认为确认，单击一次变为取消，再单击一次回到确认。


## Experimental MonoFast menu path (branch: experimental-monofast-gpl3)

- Image-library menu pages use the experimental 1bpp MonoFast waveform path; ordinary photo uploads and display continue using the original six-color OTP path.
- Menu selection and confirmation changes redraw the triangle marker through MonoFast. The marker reflects the selected list item and confirm/cancel choice.
- The controller still receives a full 172800-byte RAM plane. This is not hardware window/partial-address refresh; unchanged pixels are encoded as HOLD transitions so the waveform can suppress unnecessary pigment movement.
- The first transition from six-color/native mode performs a full-clear waveform before establishing the mono previous-frame baseline. Later menu redraws use differential transitions.
- The 43,200-byte previous mono frame is allocated lazily, preferring PSRAM and falling back to internal 8-bit RAM. If neither allocation succeeds, MonoFast fails safely and the panel recovery path runs.
- Waveform LUTs and differential encoding are adapted from FrameFilm's EPD037A02/JD7601 driver. These files are GPL-3.0-or-later; see `LICENSES/FrameFilm-GPL-3.0.txt`. This experimental branch is not merged into `main`.
- This branch has not yet been compiled with ESP-IDF 5.5 or validated on the physical panel. The first mono clear, polarity, refresh timing, and subsequent photo restoration require hardware testing before production use.
