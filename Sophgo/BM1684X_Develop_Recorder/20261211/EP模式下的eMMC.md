# RK3588 通过 PCIe 能不能访问 BM1684X 的 eMMC

## 问题

2026-12-11，RK3588 接两张 BM1684X。两卡 4 KiB 写入回读都成功，希望继续访问模组上的 64 GB eMMC。先确认 SDK 到底读写了什么。

## 关键日志

```text
卡 0    verified_bytes=4096    veth0    NO-CARRIER
卡 1    verified_bytes=4096    veth1    NO-CARRIER
```

以上为本轮两项检查的摘录。主机创建了虚拟网口，卡端握手未完成。未对 eMMC 做写入测试。

## 排查过程

1. `bm_memcpy_s2d` 和 `bm_memcpy_d2s` 验证的是主机与卡上 DDR 之间的数据传输。SDK 分配的设备内存地址不能当成 eMMC 扇区地址。
2. 查看卡端启动阶段。BL1 从 SPI 加载 BL2，随后走 PCIe 启动分支等待主机下发后续镜像。此时尚未进入卡端 Linux，不能根据这段日志判断存储枚举结果。
3. 核对 v24、v25、v26 的 `bm1684x_ep.dts` 和 `bm1684x_mix.dts`，两种默认配置都删除了 `bm-emmc@50100000`。反查 v24、v25 的已编译 DTB 也没有该节点。默认 MIX 有虚拟网络配置，仍缺 eMMC 节点。

## 结果

当前默认配置下卡端 Linux 不会枚举这颗 eMMC。虚拟网口握手和存储枚举要分开排查。即使网络接通，还需要卡端能识别存储并提供读写服务。

后续若启用，先用单张开发卡测试保留 eMMC 节点的 MIX 镜像，查实际加载的设备树、`dmesg` 和 `lsblk`，确认卡端可读后再向 RK3588 回传样本并校验。定制镜像与 eMMC 实测均未完成。

[返回 BM1684X](../bm1684x.md) · [EP Demo 实机检查](../../../Projects/1684x-ep-demo/review.md)
