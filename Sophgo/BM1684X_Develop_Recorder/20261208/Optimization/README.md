# BM1684X V26 诊断与启动优化

2026-12-08 核对编译服务器的 V26 SDK 工作区。Depthgo 诊断程序、ZX systemd/udev 配置、样例及测试当时为未跟踪文件。公共日志归档脚本和 Linux 看门狗驱动已有未提交改动。源码快照保留了当时的文件内容、执行权限和服务符号链接。

| 模块 | 工作区实现 | 样机复核重点 |
| --- | --- | --- |
| 启动与日志 | 公共 last_kmsg 服务校验归档后清理 pstore；ZX 在 multimedia_self_check 前限时快查，后台定时补采 | 对齐归档、故障摘要和业务启动时间，验证异常和超时仍可进入业务 |
| 自检与取证 | depthgo-diag 汇总版本、板卡、RTC 和资源，使用固定样例做 H.264 解码与 TPU 比对，可预览并离线导出。另有串口连续采集与 Recovery 导出工具 | 板端核验样例输出，断网导出，并将摘要对回同一轮启动记录 |
| 启动服务 | ZX 按 USB 网络接口枚举触发 Quectel 拨号，屏蔽 atopacct，保留 atop。构建包含 ARM64 Tailscale 1.106.4 | 在有、无模块和热插拔场景复查拨号、启动耗时及连接 |
| 看门狗 | ZX 正常启动镜像以设备树策略启用用户态心跳。depthgo-health 检查 PID 1 和 journal，bmwdt 同时要求在线 CPU 和系统心跳健康才续期 | 确认实际镜像选中该策略，验证复位后 boot_id、现场日志及高负载下的行为 |

[优化源码与自检样例](V26-SDK源码快照.tar.gz) 包含 bootloader-arm64 中的 ZX overlay、公共归档脚本及 Linux 的 bmwdt.c。构建阶段写入设备树和集成 profile 的逻辑在[编译构建快照](../Build/README.md)。外部 Tailscale 安装包按 SDK 路径留有[依赖校验值](Tailscale依赖.sha256)。

[服务器端验收说明](Depthgo样机验收.md) · [12 月 7 日样机观察与改进计划](BM1684X-V26-下一步改进计划（综合版）.pdf) · [联合验证计划](../BM1684X-V26-OTA与优化联合计划.xlsx)

当日提交后的源码版本与验证结果见[编译构建同步记录](../Build/README.md#当日提交与同步结果)。
