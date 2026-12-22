# RV1106 腕部 R1 · AP6256 从 SDIO 枚举到无线 SSH

2026-12-19 至 21　[平台记录](../../rv1106.md) · [摄像头](../README.md) · [板测摘要](board-checks.log)

**两块 R1 在独立供电下均完成 5 GHz 关联、DHCP 和无线 SSH。** 2.4 GHz 已扫描到目标，尚未验证关联。天线对照只做了短时收发，持续吞吐、断线恢复和长稳还要单测。

## 先沿启动顺序读源码

```text
U24 PA2 提供低频时钟 → GPIO1_D1 释放复位 → SDIO 枚举
  → S60 装 cfg80211、bcmdhd → 加载固件和 NVRAM → wlan0 up
  → S64 有单板密钥时启动本地 SSH，供 USB 调试
  → S65 检查启动条件 → 关联 → 获得地址 → 在 wlan0 上启动 SSH
```

| 层次 | 阅读入口 | 重点 |
| --- | --- | --- |
| 时钟和供电 | [Wi-Fi DTS](../sysdrv/source/kernel/arch/arm/boot/dts/rv1106g-xingtun-wrist-r1-wifi.dts) | AP6256 的 LPO 来自 U24 的 PA2。`mmc-pwrseq-simple` 用 GPIO1_D1 低有效复位，上电延时 300 ms。GPIO1_D0 是高有效 HOST_WAKE |
| 总线 | 同一份 DTS 的 `&sdio` | SDMMC1 M0，四线，不可移除，支持 SDIO IRQ。时钟上限 50 MHz，首板实测 49.5 MHz。`keep-power-in-suspend` 是配置，休眠唤醒仍需实测 |
| 内核 | [配置片段](../sysdrv/source/kernel/arch/arm/configs/rv1106-wrist-wifi.config) | `aaf7fe16f` 让 SDIO 休眠回调受 `CONFIG_PM_SLEEP` 保护。`982465272` 加入板级 DTS，启用 AP6XXX 模块、BCMDHD SDIO 和动态缓冲 |
| 打包 | [板型](../project/cfg/BoardConfig_IPC/BoardConfig-SPI_NAND-NONE-RV1106_WRIST_R1-DEFAULT.mk) → [wrist-r1.sh](../project/cfg/BoardConfig_IPC/wrist-r1.sh) → [早期 wrist-wifi.sh](../project/cfg/BoardConfig_IPC/wrist-wifi.sh) | `f44f1b1` 引入 AP6256 打包。检查 `/oem/usr/ko` 的模块以及 `/lib/firmware` 的 `fw_bcm43456c5_ag.bin`、`nvram_ap6256.txt`。移除不匹配的 EVB 联网脚本 |
| 网卡 | [S60wrist-wifi](etc/init.d/S60wrist-wifi) | 依次加载 cfg80211 和 bcmdhd，拉起 wlan0。此时可能尚未关联，也没有 IP |
| USB 调试 | [S64wrist-ssh](etc/init.d/S64wrist-ssh) | 已有本板 hostkey 与授权公钥时，Dropbear 监听 `127.0.0.1:2202`，可通过 ADB 转发访问 |
| 自动联网 | [S65wrist-net](etc/init.d/S65wrist-net) | 读取单板配置，检查供电场景和 TCP ADB，设置发射功率限制，启动 wpa_supplicant、DHCP 和无线 SSH |

**版本边界**　[相机 DTS](../sysdrv/source/kernel/arch/arm/boot/dts/rv1106g-xingtun-wrist-r1-camera.dts) 包含 Wi-Fi DTS，两个外设共用 DEFAULT 板型。归档中的构建脚本对应 cfg `89e8a22` 阶段，早期 Wi-Fi 脚本中的板型描述会被上层脚本覆盖。后续 cfg `0329f4a` 加入无线 SSH，kernel 仍是 `ff98d19bc`。这里的 S60、S64、S65 直接取自新版首烧包 rootfs，和镜像内的相机程序、固件一起列入 [文件摘要](image-files.txt)。完整构建请使用对应 SDK，镜像不预置热点或单板 SSH 身份。

## S65 为什么有时没有联网

在 [S65wrist-net](etc/init.d/S65wrist-net) 中先找 `start)` 和 `connect)`，按实际执行顺序区分四个停点。

1. **未启用。** `/etc/wrist-net/enabled` 控制自动连接。启用后还要有本板的 `wpa.conf` 和 `authorized_keys`。脚本把连接过程放到后台，启动脚本返回不代表已经联网。
2. **电脑 USB 连接。** 存在 `skip-usb` 时等待 8 秒再读 UDC 状态。只在 `not attached` 时继续。电脑 USB 下通过 ADB 查到 wlan0 已启用、却没有 IP，先查这个分支。
3. **保护性退出。** 关联前将 `enabled` 改名为 `starting` 并同步文件系统。遇到复位或后续步骤失败，下次启动不会反复尝试。若 TCP ADB 的 5555 仍在监听，也会拒绝联网。先读 `/run/wrist-net/start.log`，核实供电、天线及配置，再决定是否恢复启用标记。
4. **已关联但还不能 SSH。** 验证 `wpa_state=COMPLETED` 后才配置 IPv4。默认运行 udhcpc。有 `ipv4` 文件时先检查格式并用 ARP 探测冲突。无线 Dropbear 绑定 wlan0 的 22 端口，进程检查成功后才把 `starting` 恢复为 `enabled`。本次临时静态地址测试后已切回 DHCP。

启动脚本会报告 `100 mBm`，换算为 1 dBm。它是驱动接受并回读的限制值，实际射频输出还需仪器测量。A 板较早部署的 S65 使用长串口提示，打包版改为短行 `IP <地址>`。调试 UART2 为 115200 8N1，能看见输出也要另验输入。

## 板上排查顺序

在本地串口或 ADB shell 逐层读状态。查询连接状态只输出频率和认证状态。地址每次按当前 DHCP 租约确认，换板要通过可信本地通道重新核验主机公钥。几块 R1 的 ADB 序列号相同，操作前在本地核对 wlan0 MAC。

```sh
dmesg | grep -Ei 'mmc1|sdio|dhd|firmware'
ls /sys/bus/sdio/devices
ls /sys/module/cfg80211 /sys/module/bcmdhd
ifconfig wlan0
cat /sys/class/udc/*/state
ls /etc/wrist-net
cat /run/wrist-net/start.log
limit-tx get
wpa_cli -p /run/wrist-net/ctrl -i wlan0 status | grep -E '^(freq|wpa_state)='
route -n
```

- **没有 SDIO 设备**时先查 MCU 低频时钟、复位、供电和 pinctrl。已枚举却没有 wlan0，再查模块加载顺序、固件名和 NVRAM。
- **扫描到热点但发起关联就重启**时，对比启动周期和供电条件。首板在电脑 USB 下两次观察到复位，独立供电下连通。未采电源波形，不能确定复位根因。
- **拿到 IP 仍然超时**时，先看网关收包和时延，再查 SSH 监听、路由和主机身份。仅靠一次 ping 成功很容易漏掉间歇丢包。

## 天线对照与复测边界

[脱敏日志](board-checks.log) 按板号和原始文件分组。A、B 为两块独立样板。测试热点为 5220 MHz、WPA2-PSK。B 板还扫描到 2412 MHz。

| 板子与条件 | 实测 | 能说明什么 |
| --- | --- | --- |
| A 板，独立供电 | DHCP、无线 SSH、4 KiB 双向回传通过。移除临时静态设置后重启，再次取得 DHCP 租约 | 可在重启后自动联网。板端到电脑的两次 ICMP 未收到回复，需分方向看连通性 |
| B 板，接天线前 | 已关联并获得地址，SSH 初次超时，网关 7/12 | 认证和 DHCP 成功时仍可能有丢包 |
| B 板，接天线后 | 同一启动周期、同一 AP、相同功率限制。网关 12/12，追加 30/30，后者平均 9.841 ms、最大 68.644 ms。服务器 5/5 | 观察到收包改善，保留峰值便于后续对比 |
| B 板，应用层 | 连续 5 次 SSH 登录成功，耗时 0.234～0.391 秒，4 KiB 回传一致 | 短时管理链路可用。后续另有 SSH 超时和启动周期变化，原因未定 |

下轮先测 2.4 GHz 实际关联和 DHCP，再固定电源、天线、距离与 AP，分开记录双向吞吐、长时间丢包及重连。最后叠加相机负载验证。现有 [相机长测](../long-test/README.md) 没有覆盖无线推流。原始记录位于 `data-collection/output/rv1106-r1-wifi-ssh-20261221` 和 `rv1106-r1-new-20261221`，仓库只保留筛选后的结果。
