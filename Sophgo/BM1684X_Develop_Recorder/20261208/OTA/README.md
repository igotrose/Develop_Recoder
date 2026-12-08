# BM1684X V26 标准 ZX 系统 OTA

2026-12-08 从编译服务器 V26 SDK 的 `bsp_code/bootloader-arm64` 归档。系统 OTA 实现在提交 `3de424d54`，打包入口说明在 `bf7e030f4`。本次快照另含工作区中已修改的 `scripts/ota/env.sh`。

| 阶段 | 已落盘的实现 | 阅读入口（相对 bootloader-arm64） |
| --- | --- | --- |
| 构建签名包 | 从配套的 emmcboot.itb、rootfs.tgz、opt.tgz 出包，检查内核配置、FIT 内启动逻辑与设备公钥，生成带签名的清单 | `scripts/ota/env.sh`、`scripts/ota/build-bundle` |
| 登记与预检 | enroll 登记本机策略，check 校验签名、V26 版本约束、板型、空间和既有启动基线。客户目录按设备策略保留 | `scripts/ota/edge-ota` |
| 暂存与试启动 | stage 将候选 FIT 和系统文件分别暂存在 p1、p5，p7 的 /data 共享，p6 的客户目录按策略挂载。try 设置一次性槽位，U-Boot 选择匹配板型的 FIT，initramfs 挂载对应系统 | `scripts/ota/selector.cmd`、`scripts/ota/init-slot`、`scripts/ota/init-wrapper` |
| 确认与回退 | 核验业务后显式 confirm；试启系统中的定时器在开机 15 分钟后触发 expire，仍未确认时重启。早期启动挂死须另验独立复位 | `scripts/ota/edge-ota`、`scripts/ota/edge-ota-trial.timer` |

标准 ZX 的单独打包入口是 `build_update ota [版本前缀]`。归档时在 ZX 发布目录只查到 11 月 30 日的版本。本次核对确认了实现和测试脚本，12 月候选包哈希、客户业务恢复、首启断电及回退结果仍待填入。

- [服务器 OTA 脚本与测试快照](V26-SDK源码快照.tar.gz)
- [配套编译构建改动](../Build/README.md)
- [升级方案图](边侧盒子固件升级方案.png) · [可编辑原图](边侧盒子固件升级方案.mm)
- [联合验证计划](../BM1684X-V26-OTA与优化联合计划.xlsx)

当日提交后的源码版本与验证结果见[编译构建同步记录](../Build/README.md#当日提交与同步结果)。
