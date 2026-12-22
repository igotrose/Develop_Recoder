# RV1106 腕部 R1 · RKAIQ 与 ISP32 调试

2026-12-21　[平台记录](../rv1106.md) · [Sensor 驱动和 RAW 采集](README.md) · [新版默认链路日志](evidence/final60.log) · [长测和资源开销](long-test/README.md)

**先看一行实测，再反查源码。** 运行 `r1-capture 3601`，末帧的控制状态如下。

```text
AIQ frame=3601 exp=900 gain32=164 wb=0 1.873 1.000 1.000 1.866 interval=1/60
```

- `exp=900` 是驱动曝光行数。按 90,000 行/秒换算为 10 ms。60 fps 的帧周期约 16.67 ms，曝光只占其中一部分。
- `gain32=164` 是增益控件读值，折算请求为 5.125 倍。实际寄存器档位看 [sc235hgs_set_gain_reg](sysdrv/source/kernel/drivers/media/i2c/sc235hgs.c)。
- `wb=0` 是查询白平衡成功的返回码，后面依次为 R、Gr、Gb、B 增益。这里红蓝通道都在放大。控件回读和算法查询反映当时状态，受流水线延迟影响，无法据此精确标定某一帧的实际曝光。
- `interval=1/60` 是配置读回。实际帧率再用缓冲区时间戳核算。

## 一帧图像经过哪些模块

```text
SC235HGS → RAW10 → MIPI / CIF → ISP32 → rkisp_mainpath → NV12
    ↑                            │
    │                            ↓ 统计量
    └─ 曝光行数、增益 ← RKAIQ ← IQ 参数和 AE/AWB 算法
                         └─ 白平衡、色彩矩阵、降噪等配置 → ISP32
```

Sensor 决定曝光和读出的原始信号。ISP 硬件处理图像并提供统计量，RKAIQ 在用户态根据统计和 IQ 配置调整后续帧。`r1-isp.c` 启动并协调这些模块，从主路取 NV12。要定位偏色，先用 RAW 检查 Bayer 排列和各通道是否正常，再查 IQ 的黑电平、白平衡和色彩矩阵。

### 对照两个采集入口

| 问题 | [r1-raw.c](project/cfg/BoardConfig_IPC/wrist-camera/r1-raw.c) | [r1-isp.c](project/cfg/BoardConfig_IPC/wrist-camera/r1-isp.c) |
| --- | --- | --- |
| 谁控制亮度 | 手动写曝光，或 `meter`、`auto_update` 算法 | RKAIQ 的 AE |
| 怎么测光 | 圆形视场内每隔 16 像素采绿色，减 64、截到 512 后取均值 | ISP 统计，IQ 中 15×15 网格中心权重 3，外围 1 |
| 怎么调 | 每 4 帧更新，目标 112，容差 ±7，单次调整限制在 0.5～2 倍。用最小 VBLANK 算出 [10 ms 为 900 行](README.md#帧率和曝光如何互相影响) | 起始 10 ms、2 倍，按曝光路线和动态目标调整 |
| 用来查什么 | MIPI 数据、行长、黑电平、曝光和增益是否生效 | 出图颜色、自动收敛、降噪和输出帧率 |

两边亮度统计的单位与采样区域不同。把 RAW 的 112 直接填到 ISP 的亮度目标里，无法复现同样的曝光。比较时应固定光源、视场、曝光时间和增益，分次开流。

## 读 r1-isp.c 时抓住五个位置

1. **匹配模组。** `node()` 从 sysfs 找到带 `_sc235hgs ` 的完整实体名，传给 `rk_aiq_uapi2_sysctl_init`。程序先检查 IQ BIN 可读和 `trigger_mode=0`，再保存 VBLANK、曝光及增益。
2. **建立正确的时间基准。** 即使请求 20 fps，`prepare` 前也先设置 `1/60`。本版 RKAIQ 用最小 VTS 推算行时间。先以原生速度准备 1600×1200、`RK_AIQ_WORKING_MODE_NORMAL`，避免把慢档的帧长带入行时间计算。
3. **固定目标帧率。** 通过 `rk_aiq_user_api2_ae_getExpSwAttr` 读出 AE 属性，设置 `isFpsFix=1`、`FpsValue=fps` 后写回，再 `sysctl_start`。主路队列就绪后，在 `STREAMON` 前给 Sensor 再写一次目标帧间隔。固定帧率时，AE 仍可在一帧预算内调整快门和增益。
4. **确认输出有效。** `VIDIOC_S_FMT` 后逐项核对 NV12、1600×1200、stride 1600、单 plane 和 2,880,000 字节。申请 4 个 MMAP 缓冲，接受 2～4 个。`poll` 超时 3 秒。每帧检查序号、长度、错误位，在第 15 帧、每 60 帧及指定末帧读取控制值。
5. **按顺序退出。** `shutdown_isp()` 先 `STREAMOFF`，再停止并释放 RKAIQ，随后恢复 VBLANK、曝光和增益。先恢复帧长才能容纳慢档的旧曝光。回归时还要重开 RAW，检查 [CIF 帧号修复](README.md#从-isp-切回-raw-后帧号异常)。

`r1-capture 0` 持续采集，到 SIGINT 或 SIGTERM 退出。指定有限帧数和文件名只保存末帧。60 fps 连续写未压缩 NV12 需要约 172.8 MB/s 的净数据吞吐，本次测试只验证取帧和末帧保存。

## 一份 IQ 如何从源码进入板子

按 [打包脚本](project/cfg/BoardConfig_IPC/wrist-r1.sh) → [r1-iq.py](project/cfg/BoardConfig_IPC/wrist-camera/r1-iq.py) → [调试 JSON](iq/sc235hgs_ZC-XT01_default.json) → [板端 BIN](iq/sc235hgs_ZC-XT01_default.bin) 阅读。先读几十行 `tune()`，再搜索 JSON 对应字段，容易看清哪些参数是这次改的。

1. 使用 RV1106 SDK 中的 `sc230ai_CMK-OT2115-PC1_30IRC-F16.json` 作模板。`sensor_calib` 是公共配置，`main_scene[0].sub_scene` 下的 `day` 和 `night` 各有 `scene_isp32`。脚本对两套场景都做调整。
2. 同版 `host/j2s4b` 将 JSON 编译成 BIN。`r1-isp` 使用 `-DISP_HW_V32` 和配套 RKAIQ 头文件，运行时依赖 `librkaiq.so`。更换 SDK 要一起验证编译器、结构定义和动态库。
3. [DTS](sysdrv/source/kernel/arch/arm/boot/dts/rv1106g-xingtun-wrist-r1-camera.dts) 中的模组名 `ZC-XT01`、镜头名 `default` 对应 `sc235hgs_ZC-XT01_default.bin`。安装到 `/oem/usr/share/iqfiles/`，由 `/etc/iqfiles` 链接访问。程序也显式检查这个文件名。改模组名要同时复查这三处。
4. 新版 BIN 为 263,948 字节，SHA-256 以 `f6efc120` 开头，与 [镜像内文件](evidence/driver-check.log) 一致。[旧版板端回读 BIN](baseline-960/sc235hgs_ZC-XT01_default.bin) 以 `9947d44b` 开头。归档 JSON 沿用前版调试输入，cfg 本次改动集中在 RAW 测光和说明，未改 `r1-iq.py`。核对具体产物以 [完整摘要](SHA256SUMS) 为准。归档只包含相机相关源码和生成结果，RKAIQ 库、工具和原始模板需用配套 SDK。

### 改了哪些参数，为什么改

| 在 JSON 搜索 | 本次设置 | 复习时核对 |
| --- | --- | --- |
| `Gain2Reg`、`Time2Reg`、`CISLinTimeRegMaxFac` | 增益 1～12 倍映射为 32～384，线性曝光上限系数 `[1,18]`，关闭 HDR | 与驱动增益单位和 VTS−18 同步，换表时复核时间换算 |
| `AecAntiFlicker`、`Route`、`DySetpoint` | 50 Hz 防闪，路线先延长到 10 ms，再增益至 12 倍，动态目标从 48 降至 36 | 100 Hz 亮度波动的一个周期是 10 ms。调暗环境时观察高光剪切、噪声、条纹和运动模糊 |
| `ablcV32_calib` | RAW10 黑电平约 64，BLC0 使用 12 bit 标度，四通道先取 64 × 4 = 256 | 用遮光帧分别验证 R、Gr、Gb、B 的基线 |
| `lsc_v2` | 关闭模板镜头阴影校正，AWB 也旁路 LSC | 鱼眼模组需要自己的均匀场数据，当前边缘仍可能偏暗 |
| `wb_v32`、`ccm_calib_v2` | 开自动白平衡，颜色矩阵取 `0.55 × 模板矩阵 + 0.45 × 单位矩阵` | 模板光源模型待替换。用中性灰查白平衡，用色卡查色彩还原 |
| `bayer2dnr_v23`、`bayertnr_v23`、`ynr_v22`、`cnr_v30` | 开启 Bayer 空域、时域以及亮度和色度降噪 | 噪声模型仍来自模板。静态平滑与运动细节要分开看 |

**调参陷阱**　每次用原始模板运行 `r1-iq.py`。归档 JSON 已经混合过一次 CCM，重复作为脚本输入会使颜色矩阵进一步接近单位矩阵。实验时可以把候选 BIN 放在单独目录，保留相同文件名，运行 `r1-capture 301 /tmp/candidate.nv12 60 /tmp/iq-test`，便于和默认目录比较。

## 如何核对板测数据

### 新版 864 Mbps 帧率和稳定性

从 [最终长测](evidence/final60.log) 取首末帧时间戳。`3600 × 1000000 / (69833742 − 9833621) ≈ 60.000 fps`。程序统计帧周期 16.536～16.799 ms，`gaps=0 errors=0`。[切换日志](evidence/final-modes.log) 中 ISP 20 和 30 档分别为 81 帧 20.000 fps、121 帧 29.999 fps。经过 RAW 手动和自动曝光测试，返回 ISP 后 181 帧为 59.998 fps。[退出检查](evidence/final-rest.log) 记录了挂起和三路电源使能拉低。

在本目录运行 [离线复习脚本](tools/review.py)，只需 Python 3。脚本检查文件摘要、驱动与寄存器时序、IQ 曝光余量和日志帧率。日志只保留抽样帧，逐帧断序和极值沿用板端程序的汇总。

```sh
python tools/review.py
```

### 新旧 Sensor 时序对照

| 同一套自动曝光 IQ | 旧版 960 Mbps | 新版 864 Mbps |
| --- | --- | --- |
| 1801 帧实测 | [60.000 fps](evidence/A960.log) | [60.000 fps](evidence/B864.log) |
| `/proc/rkisp` 主路 delay | [16 ms](evidence/A960.state) | [13 ms](evidence/B864.state) |
| 曝光步进 / 10 ms 行数 | 13.333 µs / 750 | 11.111 µs / 900 |

这里的 delay 是帧时间戳到 ISP 缓冲完成的整数毫秒快照，无法据此判断整机端到端延迟。每 lane 标称速率下降 10%，输出仍为 1600×1200 NV12，每帧 2,880,000 字节。功耗和信号裕量未测。

另一次对照固定 10 ms、5 倍增益，每版采 150 帧，后 90 帧取样。[noise_compare.py](tools/noise_compare.py) 算出的 [墙面、天花板、暗部时域标准差中位数](evidence/noise.txt) 分别为 0.567 → 0.588、0.533 → 0.532、0.509 → 0.517。场景有变化，数据不足以支持画质明显提升。此次选用新表主要看链路速率与曝光步进。

### 旧版 960 Mbps 的降噪开关实验

这组实验固定传感器时序，比较降噪开关。与上面的换表实验使用了不同的采样区域。旧版默认采集见 [1801 帧日志](evidence/isp-default.log) 和 [退出检查](evidence/isp-default-check.log)。

固定 10 ms、5 倍增益，各取 90 帧，Y 分量每 8 个像素取样一次。[noise.py](tools/noise.py) 对每个采样点计算跨 90 帧的标准差，再取区域内这些标准差的中位数。[统计结果](evidence/isp-noise.log) 如下，数值单位为 8 bit Y 码值。

| 区域 | 采样点 | 请求关闭降噪 | 请求开启降噪 |
| --- | ---: | ---: | ---: |
| 墙面 | 28 | 7.130 | 0.516 |
| 天花板 | 36 | 11.364 | 0.517 |
| 暗部 | 28 | 10.619 | 0.522 |

墙面均值从 150.602 变为 149.934，亮度接近，帧间波动减小。请求关闭时仍有部分模块运行，不能据此分离每个模块的贡献。现场 `off.y`、`on.y` 留在原工作区的 `rv1106-r1-isp-20261221`，要重跑 `noise.py` 需在含这两个文件的目录执行。

## 下次上板先做什么

1. **确认基础信号。** 固定行数与增益，拍遮光帧和均匀场。分通道、分增益检查黑电平、噪声和暗角，再决定 BLC、RAW NR、LSC 参数。
2. **确认曝光和颜色。** 固定光源拍灰卡和色卡，记录光源条件、快门、增益、白平衡、高光剪切。分别调 AE、AWB、CCM，每次只动一组参数。
3. **确认运动画质。** 同一场景增加移动物体，比较细节、拖影、锐化边缘和亮暗切换收敛时间。鱼眼几何畸变另用棋盘格标定。
4. **做回归。** 记录内核、应用版本和 BIN 摘要，重复 20/30/60 fps 及 RAW ↔ ISP 切换。外触发和 IMU 同步另测。

当前已有自由运行采集与调试 IQ 的板测证据。XT01 鱼眼专用标定、运动效果和整机同步仍待验证。
