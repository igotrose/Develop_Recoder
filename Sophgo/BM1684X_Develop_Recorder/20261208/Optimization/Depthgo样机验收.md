# V26 ZX 诊断软件与样机验收

本版在标准 ZX 镜像集成。诊断命令由 root 执行。QST 和 JD 沿用各自产品策略；三个 profile 共用经校验的 pstore 归档脚本。构建命令及供应商 DEB 入口见 SDK 的 docs/BUILD.md。

## 开机与诊断

last_kmsg.service 等待日志目录就绪，在校验压缩包与源文件一致并同步落盘后清理已归档文件。ZX 由该单元独占 pstore。快查只处理本轮归档与本轮 journal 的最近 257 条警告及以上记录，标明截断、超时和采集失败。归档与快查的启动期限分别为 4 秒、5 秒，后台每分钟补采。首版在 multimedia_self_check.service 前排序。经客户确认的服务可复用同一 Wants 和 After 配置。串口与 SSH 无该依赖。样机使用 systemctl show 获取快查的 ExecMainExitTimestampMonotonic 和业务的 ExecMainStartTimestampMonotonic，另测实际开机耗时。

| 入口 | 输出 |
| --- | --- |
| sudo depthgo-diag | 身份、板卡、MAC、启动摘要、两钟与最近自检 |
| depthgo-diag --chip-type | 脚本可读取的芯片类型 |
| sudo depthgo-diag --all | 原始本机排障视图 |
| sudo depthgo-diag --status / --resources / --rtc | 分别输出事件、资源快照、时钟状态 |
| sudo depthgo-diag --selftest | 固定 H.264 样例经 h264_bm 解码并核对四帧像素哈希；BM1684X 高斯滤波模型用固定全零输入与参考输出进行比较 |
| sudo depthgo-diag --preview | 查看允许导出的启动摘要、自检、RTC 与资源样本 |
| sudo depthgo-diag --export /mnt/usb/boot.tgz | 在指定新文件导出预览范围内的资料，现场确认后提交 |

板上以 /var/lib/depthgo 保存最近 16 轮启动记录，资源样本按约 1 MiB 轮转两份。缺样见空值或采集状态。ION 分堆已分配字节须结合板级保留区解释。完整设备码读取 /factory/OEMconfig.ini 的 DEVICE_SN；已登记 SSSE7CDE 前缀对应 SE7。未知整机或板卡型号需要出厂记录映射。驱动报告的永久 MAC 与当前地址分别列出。运行库、profile 与固件构建信息以板端实际读数为准。

## 平台、联网与校时

上报默认关闭。在 /etc/depthgo/report.json 配置 HTTPS 的 url 和 token_file，令牌文件由 root 独占读取。设备 POST 摘要。平台按设备、event_id、revision 幂等入库，成功回送含原 event_id 和数字 revision 的 JSON。设备只在匹配回执后登记已交付，断网时保留最近启动中的最新修订，退避 60 秒至 1 小时。原始日志和离线包由客户选择提交。

ZX 随包安装 Tailscale 1.106.4 ARM64，接入站点前逐台授权。Quectel 由 USB 网络接口枚举触发，核对无模块、有模块和拔插重连。ZX 内核关闭了 BSD 进程记账，本版屏蔽 atopacct，保留 atop。

RTC 使用 UTC，系统显示本地时区。在线回写由 ZX 内核 CONFIG_RTC_SYSTOHC 管理，后台记录 timesyncd 新样本和两钟读数。两钟接近仅证明读数一致。离线维护窗口可用 sudo depthgo-diag --set-rtc 'YYYY-MM-DDTHH:MM:SS+08:00' '参考钟名称'，先设 RTC 并读回，再同步系统。断电冷启动需与独立参考钟比较。

## 看门狗与救援

BM1684X ZX 标准系统（eMMC 和只读 eMMC）默认启用双条件喂狗。构建时在正常启动镜像的设备树 /chosen 写入 depthgo,require-system-heartbeat。驱动读取该策略，系统随 multi-user.target 自动启动 depthgo-health.service。Recovery 使用自己的设备树。诊断时显式内核参数 bmwdt.health_gate=0 或 1 可覆盖镜像策略。

驱动注册后，首次有效系统心跳之前有 180 秒启动宽限，期间内核仍须通过在线 CPU 检查。用户态每轮向 PID 1 发起 D-Bus 请求，并在 journal 中核对本轮随机应答，成功后向 /dev/bm-wdt-0 报告启动时钟戳，两轮之间等待 8 秒。首次成功即结束宽限。内核拒绝重复的轮次和超过 5 秒的探针结果；自动续期每 10 秒检查一次，各在线 CPU 均完成本轮工作且系统心跳距今小于 30 秒才向 MCU 续期。任一条件持续失效，MCU 从最后一次硬件续期起按 60 秒超时复位。

在样机上执行 cat /sys/module/bmwdt/parameters/health_gate（预期 Y）、systemctl is-active depthgo-health.service（预期 active）及 cat /run/depthgo-health.json（同一 boot_id 内 last_success_boottime_s 应持续递增）。量产验收需记录实际 MCU 超时、复位前后启动标识、启动及升级耗时。分别验证用户态停滞、内核失去调度与高负载下的行为。硬件复位原因不可读时保留未知。

独立采集端安装 pyserial，运行 python3 scripts/depthgo_serial_capture.py COM22 设备码 保存目录，Linux 端也可指定实际串口设备。使用与板卡匹配的电平，连接主机 TX 与采集器 RX 并共地，115200 8N1。持续记录原始字节、接收时间、偏移与连接缺口。每台设备限额 8 段，现场报障时及时复制相关片段留存。早期引导串口不能单凭时间戳推断启动归属。

ZX Recovery 内提供 depthgo-recovery-export。先通过板型认可的独立启动介质进入恢复环境，核对块设备与挂载表。对 ext4 源卷使用 ro,noload 挂载，另挂可写外置介质。在恢复控制台运行 depthgo-recovery-export /mnt/source 相对文件名 /mnt/usb，输出独立目录及 SHA256SUMS。工具只复制并比较文件。启动介质、源卷识别和完整掉电恢复链由样机验收。

## 构建回归

在 SDK 根目录运行 python3 bootloader-arm64/scripts/tests/test_product_profiles.py 与 python3 bootloader-arm64/scripts/tests/test_depthgo_v26.py。另在隔离构建输出目录使用 ZX 内核配置交叉编译 bmwdt.o。VDEC、TPU、看门狗复位、离线校时、串口跨重启和独立 Recovery 均需按板卡与固件填入实测记录。

