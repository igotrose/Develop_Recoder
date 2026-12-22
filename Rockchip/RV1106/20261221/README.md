# RV1106 腕部 R1 · SC235HGS 驱动与采集

2026-12-21　[平台记录](../rv1106.md) · [ISP 与 IQ](ISP.md) · [实测日志](evidence/) · [135 分钟长测](long-test/README.md) · [AP6256](wifi/README.md)

**当前实机使用 SC235HGS 0.3.0，中彩 XT01 0x6D 表，双 lane、每 lane 864 Mbps。** 默认 `r1-capture` 经 ISP32 输出 1600×1200 NV12。重启后连续采集 [3601 帧](evidence/final60.log)，实测 60.000 fps，断序和错误均为 0。[960 Mbps 旧版源码和 IQ](baseline-960/) 留作对照。

**第一次复习，沿一帧图像走一遍。** 先在设备树里找到信号经过的端口，再看驱动何时写开流寄存器，最后看用户程序从哪个节点取到多少字节。第二遍从 [实机寄存器](evidence/final60.state) 反推行时间和曝光，核对 [驱动改动](patches/ff98d19bc-sc235hgs-864.patch) 和 [RAW 防频闪改动](patches/89e8a22-raw-ae.patch)。

```text
控制   r1-raw 或 RKAIQ → V4L2 subdev → sc235hgs.c → I²C4 → SC235HGS
图像   SC235HGS → CSI-2 双 lane → csi2_dphy0 → mipi0_csi2 → rkcif_mipi_lvds
          ├─ CIF 直采 → stream_cif_mipi_id0 → r1-raw → BG10
          └─ rkcif_mipi_lvds_sditf → rkisp_vir0 → rkisp_mainpath → r1-capture → NV12
反馈   ISP 统计量 → RKAIQ → 更新曝光、增益、白平衡等参数 → 后续帧
```

## 从上电到第一帧

### 1. 先看板级连线

打开 [相机 DTS](sysdrv/source/kernel/arch/arm/boot/dts/rv1106g-xingtun-wrist-r1-camera.dts)，从 `&i2c4` 下的 `0x30` 开始。分别沿电源引用和 `remote-endpoint` 走一次。前者决定能否唤醒模组，后者决定数据送到哪里。

| 信号 | R1 接法 | 排查重点 |
| --- | --- | --- |
| I²C4 M2 | GPIO3_C7 / GPIO3_D0，400 kHz | 七位地址 `0x30`，Linux 设备 `4-0030` |
| DOVDD / DVDD / AVDD | GPIO1_D3 / GPIO1_C7 / GPIO1_C6 分别使能 1.8 / 1.2 / 2.8 V | DOVDD 与模组 IMU 共用。AVDD 与新资料的 3.0 V 条件有差异，需核对模组要求 |
| XVCLK / XSHUTDN | GPIO3_C4 输出 24 MHz，GPIO3_D3 低有效复位 | `GPIO_ACTIVE_LOW` 下，驱动写逻辑 1 会拉低引脚 |
| MIPI | Sensor 与 D-PHY 两端均为 `data-lanes = <1 2>` | 检查两端互指、PHY、CSI、CIF 和 ISP 节点是否启用 |

### 2. 跟读内核驱动

[配置片段](sysdrv/source/kernel/arch/arm/configs/rv1106-wrist-camera.config) 把驱动编为模块。[S61wrist-camera](project/cfg/BoardConfig_IPC/S61wrist-camera) 从 `/oem/usr/ko` 加载 CIF、ISP、DPHY 和 Sensor 等模块，随后检查 `4-0030/driver` 是否绑定。该脚本只完成注册，应用申请采集后才开始出图。

| [sc235hgs.c](sysdrv/source/kernel/drivers/media/i2c/sc235hgs.c) 中搜索 | 读代码时要回答的问题 |
| --- | --- |
| `sc235hgs_probe` → `sc235hgs_initialize_controls` | 模组名、镜头名从哪里来？VBLANK、曝光、增益的范围及默认值在哪里注册？ |
| `__sc235hgs_power_on` | 先保持复位，依次打开 DOVDD、DVDD、AVDD，每路等 1～1.5 ms。使能时钟再等 1～1.5 ms，释放复位后等 6～8 ms。掉电时先复位、停时钟，再逆序关电 |
| `sc235hgs_check_sensor_id` | 从 `0x3107/08` 读到 `0xCB6D` 证明控制通路可用。MIPI 上有没有帧仍要单独验证 |
| `sc235hgs_s_stream` → `__sc235hgs_start_stream` | runtime PM 唤醒后写模式表，回放 V4L2 控件，配置触发模式，最后写 `0x2100 = 1` |
| `sc235hgs_set_ctrl` | 设备休眠时可以先缓存控件。开流时 `__v4l2_ctrl_handler_setup` 会覆盖表里的初始曝光和帧长 |

**最容易抄错的两个地址**是软复位 `0x2103` 和开流 `0x2100`。移植时要查 SC235HGS 自己的表，沿用 SC2336 的 `0x0103/0x0100` 会把排查方向带偏。

## 帧率和曝光如何互相影响

### 1. 从实机回读辨认版本

先读 [驱动版本与打包检查](evidence/driver-check.log)，确认 `driver version: 00.03.00`、`id cb6d` 和 `data_rate_mbps 864`。再看 [新版开流回读](evidence/final60.state) 与 [旧版回读](evidence/A960.state)。`3208: 06 40 04 b0 04 b0 05 dc` 从 `0x3208` 连读八字节，每两个字节高位在前。

| 寄存器或参数 | 旧版 0.2.0 | 当前 0.3.0 | 含义 |
| --- | --- | --- | --- |
| `0x301F` | `0x42` | `0x6D` | 模式表标识 |
| `0x3208～0x320B` | 1600×1200 | 1600×1200 | 输出宽高 |
| `0x320C/D` | `0x0500` = 1280 | `0x04B0` = 1200 | 传感器每行计数 HTS |
| `0x320E/F` @60 fps | `0x04E2` = 1250 | `0x05DC` = 1500 | 每帧总行数 VTS |
| `0x4837` | `0x1E` | `0x13` | MIPI 时序，接收端分别报告 960 / 864 Mbps |
| `0x3E00～0x3E02` @10 ms | `00 2E E0` = 750 行 | `00 38 40` = 900 行 | 曝光按行计数 |

[三版寄存器对照](evidence/SC235HGS-registers.csv) 中间一列为旧版 960 Mbps，最右一列为中彩 V01P08_20261120。表里每个地址只列最后一次显式写入，横线表示未显式写入。比如厂商表结尾有开流，驱动把这一步留给 `s_stream`。复位、延时和控件回放顺序以 [sc235hgs.c](sysdrv/source/kernel/drivers/media/i2c/sc235hgs.c) 为准。

中彩文件的 `SlaveID=0x60` 是 8 位写地址，右移一位得到 Linux 的 `0x30`。文件名里的 `0x6D` 对应 `0x301F` 的值，芯片 ID 仍是 `0xCB6D`。名称中的 100 fps 与本模式时序不符，本轮最高验证到 60 fps。实板 AVDD 保持 2.8 V，厂商测试配置为 3.0 V，量产前还需确认适用范围。

### 2. 同一行时间，两套单位

[新版驱动补丁](patches/ff98d19bc-sc235hgs-864.patch) 最值得读的改动是把 `SC235HGS_HTS` 和 `SC235HGS_LINE_PIXELS` 分开。前者写传感器寄存器，后者赋给 `supported_modes[].hts_def`，用于 V4L2 和 RKAIQ 计算。

```text
传感器行时间 = 1200 ticks / 108 MHz = 11.111 µs
V4L2 行时间  = 1920 pixels / 172.8 Mpixel/s = 11.111 µs
HBLANK       = 1920 − 1600 = 320 像素周期
像素率       = 1920 × 90000 = 172.8 Mpixel/s
LINK_FREQ    = 172.8 MHz × RAW10 的 10 bit / (2 lane × 2) = 432 MHz
每 lane 速率 = 432 MHz × 2 = 864 Mbps
```

旧驱动用 `2 × HTS` 得到像素行长。换表后照搬就会得到 2400，传给 AE 的行时间会偏长。直接用 1200 减有效宽度 1600 则会算出负的水平消隐。排查曝光时应同时检查寄存器和驱动对外报告的参数。

### 3. 切档为什么要先缩短曝光

本版自由运行时行频固定为 90,000 行/秒。`VTS = 90000 / fps`，`VBLANK = VTS − 1200`，最大曝光为 `VTS − 18` 行。每毫秒 90 行。

| fps | VTS | VBLANK | 最大曝光 | 最长时间 | [RAW 手动上限 / 自动曝光](evidence/final-modes.log) |
| ---: | ---: | ---: | ---: | ---: | --- |
| 20 | 4500 | 3300 | 4482 行 | 49.80 ms | 各 41 帧，均为 20.000 fps |
| 30 | 3000 | 1800 | 2982 行 | 33.13 ms | 各 61 帧，均为 30.000 fps |
| 60 | 1500 | 300 | 1482 行 | 16.47 ms | 各 121 帧，均为 60.000 fps |

[早期帧率补丁](patches/132104bee-sc235hgs-fps.patch) 记录了预留 18 行的由来。旧版按手册取 VTS−6 时，实测帧周期多出约 7 行。新版保留 18 行余量并复测了上表三个上限。`sc235hgs_s_frame_interval` 通过 VBLANK 改档，`sc235hgs_set_ctrl` 先缩短超限的旧曝光，再更新控件范围，最后写 VTS。从 20 fps、4482 行切到 60 fps，曝光必须先收至 1482 行以内。

**区分初始化、默认控件和运行值。** 模式表 `0x3e00～02 = 00 5D 60` 对应 1494 行，V4L2 的 `exp_def` 为 1482 行，初始化控件会在开流前回放。开流后 AE 又能调到 900 行。驱动 `vts_def` 对应 20 fps，默认 ISP 应用主动请求 60 fps。

### 4. 为什么三档都打印 10ms=900 lines

打开 [r1-raw.c](project/cfg/BoardConfig_IPC/wrist-camera/r1-raw.c) 的 `mains_period_lines()`。50 Hz 市电下按 100 Hz 光照周期取 10 ms。两版最高档都是 60 fps，因此 10 ms 恰好是最短帧周期的 3/5。程序通过 `VIDIOC_QUERYCTRL` 读取 VBLANK 的**最小值**，四舍五入到整行。

```text
period = ((height + q.minimum) * 3 + 2) / 5     // C 整数除法
旧版   = ((1200 +  50) * 3 + 2) / 5 = 750 行
新版   = ((1200 + 300) * 3 + 2) / 5 = 900 行
```

若误用 20 fps 的当前 VBLANK，结果会变成 2700 行，即 30 ms。`auto_update` 在慢快门区按周期向下取整，剩余曝光量用增益补足。60 fps 时手动上限是 1482 行，自动曝光能取的最长整周期为 900 行。若最高帧率或光源频率改变，要重新推导 3/5 这个系数。

**手算一次回读。** 900 行是 `0x384`，按 `0x3e00[3:0] / 0x3e01 / 0x3e02[7:4]` 拆为 `00 38 40`。增益控件以 32 为 1 倍，`sc235hgs_set_gain_reg` 分解到 `0x3e08/09` 模拟粗细档，必要时用 `0x3e06/07` 补数字增益。

## 从设备节点到图像文件

板上先看 `/sys/class/video4linux/*/name`。本次 `m00_b_sc235hgs 4-0030` 是 `/dev/v4l-subdev2`，CIF 是 `/dev/video0`，ISP 主路是 `/dev/video11`。设备号会变，代码按名称查找。以下命令在已装本版程序的 R1 上逐条运行，RAW 和 ISP 互斥。联调 IMU 时，停相机前要先停 IMU 并让 MCU 相关引脚恢复高阻。

```sh
cat /sys/module/sc235hgs/parameters/trigger_mode    # 本轮为 0，自由运行
cat /sys/class/video4linux/*/name
readlink /usr/bin/r1-capture                       # r1-isp
r1-capture 301 /tmp/test.nv12                      # 默认 60 fps，保存最后一帧
r1-capture 151 - 30                                # 只统计
r1-raw 120 /tmp/test.raw auto 60                   # RAW 简易测光
r1-raw 121 - 1482 60                               # 手动曝光，单位为行
```

按 [r1-raw.c](project/cfg/BoardConfig_IPC/wrist-camera/r1-raw.c) 和 [r1-isp.c](project/cfg/BoardConfig_IPC/wrist-camera/r1-isp.c) 的 `main` 对照阅读。都用 `S_FMT → REQBUFS → QUERYBUF → mmap → QBUF → STREAMON` 建立队列。循环 `poll → DQBUF → 验证 → QBUF`，最后 `STREAMOFF`。`sequence` 看断序，`timestamp` 看周期，`bytesused` 与错误标志看帧是否完整。缓冲区归还后，驱动就可以覆盖它。

| 数据 | 内存布局 | 单帧字节 | 预览用什么 |
| --- | --- | ---: | --- |
| CIF BG10 | BGGR，每 4 像素打成 5 字节。有效行长 2000，stride 2048，先去掉每行末尾 48 字节再按小端 10 bit 拆包 | 2,457,600 | [fixed.py](tools/fixed.py) 做去马赛克、固定黑电平、白平衡与伽马，适合查排列和曝光 |
| ISP NV12 | 一个 V4L2 plane，前 1200 行 Y，后 600 行交错 UV，stride 1600 | 2,880,000 | [nv12.py](project/cfg/BoardConfig_IPC/wrist-camera/nv12.py) 按全范围 BT.601 转换 |

主机安装 NumPy、OpenCV 后，在本目录运行。输出图像与输入文件同名，复测用不同文件名避免覆盖。

```sh
adb pull /tmp/test.raw .
adb pull /tmp/test.nv12 .
python tools/fixed.py test.raw
python project/cfg/BoardConfig_IPC/wrist-camera/nv12.py test.nv12
```

## 从 ISP 切回 RAW 后帧号异常

**现象**　ISP 停流后再开 CIF，能收到数据，但 `sequence` 异常为 `0xffffffff`。先比较帧长度、时间戳和序号，区分数据中断和帧号没有递增。

**原因**　SDITF 的 `rdbk_mode` 可能保留上一次的 `ONLINE`。旧逻辑继续等待 ISP 的帧开始中断，独立 RAW 采集没有这个中断，CIF 本地计数也被跳过。

**修复与回归**　[内核补丁](patches/d1cd117c3-cif-sequence.patch) 增加 `rkcif_count_local_frames`，在独立 `RKCIF_STREAM_MODE_CAPTURE` 下恢复本地帧计数和唤醒计数。按 [切换日志](evidence/isp-final.log) 依次检查 RAW 20 → ISP 20/30/60 → RAW 20，最后一段 RAW 25 帧为 20.000 fps，均无断序和错误。只从冷启动测一次 RAW 会漏掉这个问题。

## 源码版本与构建范围

归档保留 SDK 相对目录。本次相机快照在 `wrist-r1` 对应 kernel `ff98d19bc`、project/cfg `89e8a22`、manifest `eac46e8`。前版 kernel `d1cd117c3` 和 cfg `2daa911` 对应 [960 Mbps 快照](baseline-960/) 及 [旧 RAW 日志](evidence/raw-summary.log)。[驱动补丁](patches/ff98d19bc-sc235hgs-864.patch) 相对内核仓库，[应用补丁](patches/89e8a22-raw-ae.patch) 相对 cfg 仓库，当前快照已包含这些代码改动。完整构建还要使用同版 SDK 的基础板 DTS、Kconfig/Makefile、外设脚本、交叉工具链和 RKAIQ 库。

从 [板型配置](project/cfg/BoardConfig_IPC/BoardConfig-SPI_NAND-NONE-RV1106_WRIST_R1-DEFAULT.mk) 入口读到 [wrist-r1.sh](project/cfg/BoardConfig_IPC/wrist-r1.sh)，检查 CMA、模块、用户程序、IQ 与软链接。下面是同版 Linux SDK 根目录的复核步骤，要求已选好 R1 板型，并备有 `fdtget`。

```sh
test "$(basename "$(readlink -e .BoardConfig.mk)")" = "BoardConfig-SPI_NAND-NONE-RV1106_WRIST_R1-DEFAULT.mk" || exit 1
./build.sh check || exit 1
./build.sh all || exit 1
python3 project/cfg/BoardConfig_IPC/wrist-camera/verify-fit.py output/image/boot.img /tmp/wrist-camera.dtb
```

[verify-fit.py](project/cfg/BoardConfig_IPC/wrist-camera/verify-fit.py) 用来核对镜像和设备树。实机验证还要确认正在运行的模块、程序和 IQ 版本，并重复两条链路切换。相机版已整编并解包检查，首板只部署相机文件并重启，未刷入含 userdata 的整包。后续空板首烧使用 cfg `0329f4a` 的 [无线版镜像](wifi/README.md)，其中 `r1-raw` 与 `r1-isp` 的文件摘要和相机版一致。查看 [运行版本与镜像内文件摘要](evidence/driver-check.log)、[RAW 和 ISP 切换](evidence/final-modes.log) 及 [结束后挂起和三路电源状态](evidence/final-rest.log)。[22 日新板](../20261222/camera-check.log) 已完成相机和 IMU 同时采集，外触发及精确同步仍待验证。

下一步读 [RKAIQ 启动、IQ 调参与噪声验证](ISP.md)。没有板子时可以运行 `python tools/review.py` 复算本页数据。
