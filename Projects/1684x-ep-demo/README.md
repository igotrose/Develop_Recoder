# RK3588 + BM1684X EP 视频检测 Demo

## 项目定位

使用 AI 辅助完成的端侧视频检测 Demo，包含 PCIe 加速设备、视频处理、模型推理、HDMI 展示和性能观测。通过逐项学习将可运行功能转化为能解释、验证和维护的能力。

- 源码：[XingTunAI/bm1684x-ep-demos](https://github.com/XingTunAI/bm1684x-ep-demos)
- 本机：`C:\QIU\XingTunAI\RK3588_BM1684X\1684X-EP-demo`
- 本目录只保存开发记录，不复制源码。

## 阅读链路

```text
Python 启动脚本 → C++ 工作进程
视频 → 解码 → 预处理 → bmodel 推理 → 检测后处理 → 预览 / HDMI
                         运行统计与日志
```

设备分工、复跑命令和每轮测试条件见[移植与板测记录](review.md)。单项 SDK 调用从源码仓库的 `examples/` 开始，完整场景从 `demos/` 开始。

| 内容 | 源码仓库内入口 | 阅读目标 |
| --- | --- | --- |
| 环境 | `README.md`、`docs/setup.md` | 主机、加速卡、驱动、SDK、模型与数据 |
| 单卡启动 | `demos/hdmi_wall/run.py` | 参数、命令、日志、进程退出 |
| 数据链路 | `demos/hdmi_wall/main.cpp` | 一帧图像与资源释放 |
| 检测器 | `demos/hdmi_wall/detector/yolov8_det.cpp` | 模型输入输出及坐标还原 |
| 多卡 | `demos/hdmi_wall/multi_run.py` | 单卡理解后学习设备分配 |

## 验证基线

早期在 Windows 上只跑过单卡、多卡和 YOLOv8 启动脚本 dry-run，当时因缺少 pytest 未运行测试。以下为后续 RK3588 实机记录。

| 时间 | 开发内容 | 结果 |
| --- | --- | --- |
| 2026-12-09 | [YOLOv8n 迁移和分卡](issues/2026-12-09-PCIe输出回读与双卡分配.md) | 22 组压测，分开记录输出读取、总吞吐和最慢一路 |
| 2026-12-11 | [EP 指南 V1.0.0 与板测](review.md) | 单卡 SDK、编解码、双卡视频墙、事件抓拍与跨卡复核 |
| 2026-12-15 | [一拖二、一拖四试行 SOP](review.md#2026-12-15) | 主机单元测试通过，待整机验证 |

双卡各四路曾出现解码提前退出。32 路 × 24 FPS 逐帧检测和 4 小时稳定性仍待验证。后续回归按[问题索引](issues/README.md)跟踪。

[项目归档规则](../README.md) · [基础学习入口](../learning-plan.md)
