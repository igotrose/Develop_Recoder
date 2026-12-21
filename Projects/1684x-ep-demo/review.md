# RK3588 + BM1684X PCIe EP 开发与板测

## 2026-12-09 至 10

### 把 SoC 上的算法移到 RK3588

主程序在 RK3588 Linux ARM64 上运行，BM1684X 负责视频编解码、图像处理和模型推理。先留好 SoC 的模型、类别表、测试视频和逐帧输出。相同 BM1684X 目标、输入规格和运行时兼容时复用 bmodel，在主机上按 PCIe SDK 重新编译应用。

```text
RK3588 选卡 → 卡上 VPU 解码 → VPP 预处理 → TPU 推理
                                      ↓
主机读取结果 → 后处理 → JSONL / 网页预览 / 画框后编码
```

1. 用 `bm-smi --noloop` 和 `lspci` 核对卡号。解码、BMCV、BMRuntime 和编码使用同一个设备 ID。Python 调度多个 C++ 实例时也把设备号传到底层。
2. 排查 `bm_mem_mmap_device_mem` 和物理地址强转。SoC 的映射指针不能在 RK3588 上直接解引用。PCIe 路径先同步，按实际长度把输出复制到主机缓冲区，再做 CPU 后处理。
3. 对比同一源帧的预处理、阈值、类别、置信度与原图坐标。YOLOv8n 三端结果一致后，分别统计取帧、推理、回读和后处理。[回读耗时和分卡实验](issues/2026-12-09-PCIe输出回读与双卡分配.md) · [双卡各四路提前退出](issues/2026-12-09-多路解码提前退出.md)

## 2026-12-11

### 首版发布与单卡复跑

发布 [EP 使用指南 V1.0.0](https://github.com/XingTunAI/bm1684x-ep-demos/blob/6100430610955302a54a79484378d7c19c90c810/docs/bm1684x-pcie-ep-guide.md)（`6100430`）和 [SoC 到 PCIe 迁移指南](https://github.com/XingTunAI/bm1684x-soc-to-pcie/tree/5445483bdc5701deaaa3cd33d971ad09603950d0)（`5445483`）。`examples/` 保留设备信息、内存、BMCV、JPEG、推理和转码六项 SDK 调用，`demos/` 按场景运行。发布时 42 项相关测试通过，另校验了 PDF 和运行记录压缩包。

在已配置 PCIe SDK、模型与类别表的 RK3588 上进入 EP Demo 仓库根目录。先跑单卡，缩小故障范围。

```bash
bm-smi --noloop
bash examples/build.sh
examples/build/device_info
examples/build/memory 0
examples/build/bmcv 0
examples/build/jpeg 0
bash demos/yolov8/build.sh
bash demos/yolov8/run.sh --devices 0 --streams 1 \
  --input data/showcase/mckinney-2026.mp4 --warmup 5 --duration 20
```

两卡均读到 `verified_bytes=4096`，只说明 [DDR 读写通过](../../Sophgo/BM1684X_Develop_Recorder/20261211/EP模式下的eMMC.md)。单卡 YOLOv8s INT8 B1 只写检测记录，1080p24 街景正式测量 20.02 秒，检测 23.72 FPS，最慢窗口 23.57 FPS，服务时间 P95 为 57.66 ms。

### 编解码要分开测

卡 0，Gen2 ×1，libsophon 0.5.1，SOPHON 媒体库 0.14.0。四组独立运行，均为 1920×1080。解码使用 32 路同源本地文件，不限速、预热 6 秒、共同测量约 30 秒。编码以 fast 预设并发 12 路，从启动至最后一个 MP4 封装完成，另做软件解码回读。

| 场景 | H.264 总 FPS | H.265 总 FPS | 如何判定 |
| --- | ---: | ---: | --- |
| 32 路解码 | 729.59 | 851.47 | 按总吞吐严格大于 800，只有 H.265 通过 |
| 12 路编码 | 207.87 | 177.34 | 两组均未超过 300，成品均为 12 路各 750 帧 |

H.265 解码最慢一路 24.17 FPS，达到 25 FPS 的有 27 路。旧日志按逐路门槛会报 `fps_fail`。复核时按同一窗口的总帧数除以实际秒数，并保留最慢一路。纯解码成绩不能代替 32 路检测成绩。

```bash
bash demos/decode/rated_1080p25.sh 0
python3 demos/encode/run.py --device 0 --codec h264
python3 demos/encode/run.py --device 0 --codec hevc
```

### 视频墙能播，怎么确认每帧都检测了

```bash
bash demos/hdmi_wall/build.sh
bash demos/hdmi_wall/multi_run.sh --devices 0,1 --streams 1 \
  --duration 25 --model s --policy all --infer-fps 0 \
  --input data/showcase/mckinney-2026.mp4 --web 127.0.0.1:18086
```

电脑用 `adb forward tcp:18086 tcp:18086` 转发后访问本机 18086 端口。两张卡各一路，预热 3 秒、正式 25 秒。三轮每卡各解码 600 帧，DEC 均为 24.00 FPS，网页预览上限另设为 10 FPS。

| 送检策略 | 卡 0 检测 FPS | 卡 1 检测 FPS | 正式窗口完成帧数 |
| --- | ---: | ---: | --- |
| latest，限 5 FPS | 4.92 | 4.96 | 123 / 124 |
| latest，不限 | 23.28 | 23.56 | 582 / 589 |
| all，不限 | 23.96 | 23.96 | 599 / 599 |

`latest` 只保留最新待检帧，解除限频后仍可能跳帧。`all` 顺序处理，正式窗口各少完成一帧，含预热与收尾各解码、检测 672 帧，策略丢帧为零。要同时看卡级 `summary.json` 的窗口和全程计数。

### 录像、抓拍与跨卡复核

- **带框录像**。YOLOv8s 单路两轮正式各测 32 秒，实际处理 8.43 和 4.59 FPS，含预热的 300、167 条检测记录分别与 MP4 回读帧数一致。播放器标注 24 FPS 只表示播放速度，这两轮均未达到实时录像。
- **YOLO26s FP32**。卡 0 在 20 秒内解码并检测 480 帧。相同权重、阈值 0.25，第 0、72、144 帧分别得到 18、14、8 框，官方 Python BMCV 为 16、13、8 框。仍需按同帧检查差异。
- **大小模型协作**。卡 0 首次命中 bus，RK3588 取 292×234 的局部 JPEG，交卡 1 的 Qwen2.5-VL-3B 看图，首 token 3.199 秒。再由 Qwen2.5-1.5B 转述类别及分数，首 token 0.232 秒。两项顺序执行，期间卡 0 继续检测。负例改为 zebra，176 条记录未触发。文字转述只使用检测结果，不能独立证明图中车辆类别。

复查时从源码库 `demos/decode/rated-1080p25-results.json`、`demos/encode/README.md`、`data/showcase/board-results.json` 和 `data/showcase/yolo26-comparison.json` 找原始依据。录像另核对 `detections.jsonl`、编码提交数和成品可解码帧数。

## 2026-12-15

### 一拖二、一拖四整机测试

整理试行 SOP V0.9 和 `rockchip_test` 短测工具（`b4b112f`），覆盖主控、整机接口、多卡并发与掉卡、散热及老化。主机单元测试 10 项通过。两款整机还未按 SOP 完整实测，性能下限与老化时长待首件验证。材料在 `RK3588_BM1684X/outputs/01a278d2-0387-7303-858d-9fc28cf11ae0/`。

[返回项目](README.md) · [问题索引](issues/README.md)
