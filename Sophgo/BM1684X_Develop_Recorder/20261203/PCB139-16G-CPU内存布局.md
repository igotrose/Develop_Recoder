# BM1684X PCB139：为 4 × 4 GiB DDR 增加 CPU 专用布局

## 问题

2026-12-03，给 SM7M V1.0 做一套 CPU 专用固件。板上已有四颗 4 GiB DDR，希望 Linux 能使用原先分给加速器的内存，同时能用同一份源码编出原布局。刷入包含新设备树的包后，串口仍打印 `bitmain-bm1684x-sm7m-v1.0`，需要判断设备树到底选在哪一步。

## 环境

| 项目 | 本次配置 |
| --- | --- |
| 硬件 | BM1684X SM7M V1.0，板号 139，LPDDR4X，rank 2+2，BL2 日志显示 3600M |
| 软件 | v24 BSP，TF-A v2.7，U-Boot 2022.10，Linux 源码版本 5.4.217 |
| 代码 | `bootloader-arm64` 分支 `SS-SE7-V3-ZX`；`linux-arm64` 分支 `SS-SE7-V4` |
| 构建与刷写 | 容器 `bm1684X_v24_04_neutral_bsp`，工作目录 `/workspace`；SD 刷入 eMMC，COM15，115200 8N1 |

## 关键日志

同一块板上的两次选择发生在不同阶段。先看到 U-Boot 识别板型：

```text
found dtb@139: bitmain-bm1684x-sm7m-v1.0
Selecting config 'bitmain-bm1684x-sm7m-v1.0'
```

拔出刷机卡，在 U-Boot 手动执行 `setenv memory_model 1`、`run bootcmd` 后，eMMC 启动脚本打印：

```text
booting emmcboot.itb#config-pcb139-mm1
Using 'config-pcb139-mm1' configuration
```

第二段直接确认本次交给 Linux 的 FIT 配置。早期日志中的 `DRAM: 1 GiB` 是 U-Boot 自己报告的容量，判断 Linux 实际可管理的容量要等内核启动后读取 `MemTotal`。

## 排查过程

1. **沿板号追到启动脚本。** U-Boot 的 `board_fit_config_name_match()` 让 139 匹配 SM7M V1.0。随后 `boot.cmd.emmc` 读取 `memory_model`，从 `emmcboot.itb` 取出 Linux 设备树。原包在该变量为空时选择 `config-pcb139`，设为 `1` 后选中 `config-pcb139-mm1`。
2. **分开验证刷机介质和启动配置。** 首次刷机在 `rootfs.9-of-27.gz` 报 `inflate() returned -5`。电脑回读 SD 卡，76 个文件全部匹配服务器清单；服务器上的第 9 片通过 `gzip -t`。在板上单独读取该片，压缩数据 CRC32 匹配，解压也成功。重新刷写成功，第一次失败的原因仍未确定。
3. **定位打包依赖。** 宿主机已启用 AArch64 binfmt，打包却报 `Missing /usr/bin/qemu-aarch64-static`。`prepare_arm64_chroot()` 检查的是运行脚本的容器。将宿主机的模拟器复制到容器同一路径后，可以用 `build_package` 从打包阶段继续。

## 根因

把新 DTB 编进 FIT，只是让镜像具备第二种布局。139 板的原启动环境仍按默认值选原配置，所以需要同时具备 **Linux 设备树、FIT 配置、U-Boot 默认选择** 三项。TF-A 初始化的 DDR 频率单独生效，改变频率不能释放 Linux 设备树中的加速器预留区。

## 解决方案

| 源码提交 | 实现与阅读位置 |
| --- | --- |
| `linux-arm64 ee96452e9` | 在 `arch/arm64/boot/dts/bitmain/` 新增 `bm1684x_sm7m_v1.0_cpu16g.dts` 并登记到 Makefile。继承原 V1.0 DTS，移除 NPU/VPU/VPP 的 ION 堆及 `bitmain-ion`，禁用 TPU、VPU、VPP、JPU，保留固件预留；新增 `sophgo,memory-layout = "cpu-only"` 便于板上识别。 |
| `bootloader-arm64 afc37b10` | 在 TF-A 的 `lpddr.c` 为 PCB139 单独选择 `FREQ_3600M`，保持 rank 2+2。工作区另有其他板型的 2400M 调整，未纳入该提交。 |
| `bootloader-arm64 ca86f5e9` | `scripts/envsetup.sh` 将 `cpu16g` 传给 U-Boot 构建。启用 `CONFIG_BM1684X_PCB139_CPU16G` 时，`board.c` 在识别到 139 后设置 `memory_model=1`。`multi.its` 同时打包两种布局；`boot.cmd.emmc` 检查主、备镜像，旧 FIT 缺少 mm1 时回退到原配置。 |

### 对照源码阅读

1. 从编译参数追到 U-Boot 环境变量。在补丁中先搜 `--enable BM1684X_PCB139_CPU16G`，再搜 `env_set("memory_model", "1")`，可以看到开关如何只在识别到 139 板时生效。[BSP 编译开关、板型判断和 FIT 配置补丁](0002-bootloader-pcb139-cpu16g.patch)
2. 在 eMMC 脚本里顺着 `requested_config`、`config_sel` 和最后的 `bootm` 阅读。重点看旧镜像缺少 mm1 配置时走哪条分支。[完整启动脚本](boot.cmd.emmc)
3. 在设备树里对照 `/delete-node/`、各加速器的 `status` 和 `sophgo,memory-layout`，再看 Makefile 如何把新 DTB 加入构建。[完整 CPU 专用 DTS](bm1684x_sm7m_v1.0_cpu16g.dts) · [内核 DTS 与 Makefile 补丁](0001-linux-pcb139-cpu16g-dts.patch)
4. 要定位串口中的 `3600M`，在 TF-A 的板型分支查 `GROUP_RANK(RANK2, RANK2)` 和 `FREQ_3600M`。[PCB139 DDR 初始化补丁](0001-bootloader-pcb139-ddr3600.patch)

补丁按源码仓库分别编号。内核有一份；启动仓库的顺序是 `0001`（TF-A DDR）、`0002`（BSP 开关和 FIT）。

### 编译

在 v24 容器中加载环境，再从表中选一条命令：

```bash
cd /workspace
source bootloader-arm64/scripts/envsetup.sh
```

| 需要的产物 | 默认使用 CPU 专用布局 | 沿用原选择逻辑 |
| --- | --- | --- |
| FIP 和 SPI 固件 | `build_fip cpu16g` | `build_fip` |
| 包含 Linux DTB 的完整 SD 刷机包 | `build_bsp cpu16g` | `build_bsp` |

整包会重新构建 FIP，因此参数要传给最终执行的 `build_bsp`。仅重编 FIP 时，板上的 eMMC 镜像仍须包含 mm1 配置及相应启动脚本。产物取自 `$OUTPUT_DIR/sdcard/`。操作手册随启动仓库提交在 `docs/BM1684X-PCB139-v24-build.md`。

## 验证方法

**构建后，在容器检查 U-Boot 开关和 FIT 成员。** 前两条分别预期输出开关值 `y` 和 `fdt-pcb139-mm1`，第三条核对刷机包清单。

```bash
grep -Fx 'CONFIG_BM1684X_PCB139_CPU16G=y' "$UBOOT_BUILD_DIR/.config"
fdtget -t s "$OUTPUT_DIR/emmcboot.itb" /configurations/config-pcb139-mm1 fdt
(cd "$OUTPUT_DIR/sdcard" && md5sum -c md5.txt)
```

**上板后，分两步验收。** 刷完拔卡，冷启动且不手动设置变量，记录串口 `booting emmcboot.itb#config-pcb139-mm1`。Linux 启动后执行：

```bash
tr -d '\0' < /proc/device-tree/info/sophgo,memory-layout && echo
grep '^MemTotal:' /proc/meminfo
```

第一条预期显示 `cpu-only`。第二条记录 Linux 实际管理的 KiB，并与同板原布局比较；固件预留仍会占用部分物理内存。

## 结果

| 检查项 | 本次证据 |
| --- | --- |
| 手动选择 mm1 | 真机串口已看到 FIT 选中 `config-pcb139-mm1`。 |
| SD 刷写 | 第 9 片单独读取、解压成功，重新刷写完成。未确认卡损坏。 |
| `cpu16g` 编译开关 | 已检查参数传递、开关启停和非法参数处理。加入开关后尚未执行完整构建和免手动设置的冷启动回归。 |
| Linux 可用内存 | 本次未采集两种布局的 `MemTotal`；16 GiB 是物理容量。 |

## 下次快速处理

- **想知道实际选了哪个 DTB**：在串口搜 `booting emmcboot.itb#`。若提示 `has no config-pcb139-mm1`，核对 eMMC 上的 FIT 与刷机包是否配套。
- **同一包再次在第 9 片解压失败**：先在 U-Boot 只读测试。以下数值属于本次包，换包后应重新计算。读入长度应为 `35439753`，压缩数据 CRC32 为 `e3e5aa9e`；解压预期长度 `0x06200000`，服务器解压数据的参考 CRC32 为 `3f82509b`。

```text
if load mmc 1:1 ${ramdisk_addr_r} /rootfs.9-of-27.gz; then crc32 ${ramdisk_addr_r} ${filesize}; fi
unzip ${ramdisk_addr_r} ${unzip_addr} 0x06200000
crc32 ${unzip_addr} 0x06200000
```

只在上一条成功后继续下一条。这样可分别对照卡上文件、读入 RAM 的压缩数据和解压结果。
