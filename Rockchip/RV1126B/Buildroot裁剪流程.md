# RV1126B EVB1 V12 Buildroot 裁剪流程

目标是在原有 eMMC 分区布局上生成小于 200 MB 的 DV 发布刷机包，保留 Wi-Fi、串口、USB OTG、相机和 IMU 所需组件。发布版使用 SquashFS/XZ 只读根，相机 IQ 随根镜像交付。历史构建中，完整 `update.img` 从 436.41 MiB 降至 141.44 MiB。[各轮实测记录](rv1126b.md)

## 1. 将两次归档合入 SDK

在已选好 RV1126B EVB1 V12 DV 板型的 Rockchip Linux 6.1 SDK 根目录操作。将下方 `record` 换成 Linux 构建机上的实际路径。12 月 4 日的 release 配置继承 12 月 3 日的 debug 配置，因此两个目录都要合入。

```sh
record=/path/to/Develop_Recoder/Rockchip/RV1126B
cp -a "$record/20261203/buildroot/." buildroot/ &&
cp -a "$record/20261204/buildroot/." buildroot/

board=buildroot/board/rockchip/rv1126b
chmod +x "$board"/post-build-{common,release}.sh "$board"/prepare-readonly-root.sh \
    "$board"/deduplicate-iq.sh "$board"/pack-emmc-iq.sh
```

以上命令使用 Bash。两个 defconfig 保留原厂 DV 配置的继承关系，后续调整按下表定位。

| 阶段 | 裁剪内容及保留项 |
| --- | --- |
| [debug 配置](20261203/buildroot/configs/rockchip_rv1126b_dv_debug_defconfig) | 关闭蓝牙用户态包，保留 `rkwifibt`。[公共 post-build 脚本](20261203/buildroot/board/rockchip/rv1126b/post-build-common.sh) 跳过蓝牙启动，保留 Wi-Fi 初始化。 |
| [release 配置](20261204/buildroot/configs/rockchip_rv1126b_dv_release_defconfig) | 关闭测试包、示例和压测工具。[发布版 post-build 脚本](20261204/buildroot/board/rockchip/rv1126b/post-build-release.sh) 清理 GDB、perf、板端 adb 客户端、蓝牙补丁和 Wi-Fi 射频产测固件，保留 adbd 和联网固件。 |
| 只读根与持久化 | fakeroot 阶段对 IQ 文件去重并写入只读根的 fstab。[根镜像准备脚本](20261204/buildroot/board/rockchip/rv1126b/prepare-readonly-root.sh) 安装 [S01persistent-state](20261204/buildroot/board/rockchip/rv1126b/S01persistent-state)，首次启动时从默认值初始化 Wi-Fi 配置，并将可写状态放入已挂载的 `/userdata`。 |

## 2. 选择发布配置并构建

先在 SDK 板级配置中选用 SquashFS 根镜像和发布版设备树 `rv1126b-evb1-v12-dv-squashfs`，确认内核启动参数包含 `ro rootfstype=squashfs`，沿用原 eMMC 根分区。这些设置和设备树由配套 SDK 提供，本目录归档的是 Buildroot 部分。然后在 SDK 根目录执行：

```sh
BR2_PREFIX=RK_ buildroot/utils/config --file output/.config \
    --set-str BUILDROOT_BASE_CFG rv1126b_dv_release
grep -Fx 'RK_BUILDROOT_BASE_CFG="rv1126b_dv_release"' output/.config &&
    ./build.sh kernel && ./build.sh buildroot && ./build.sh updateimg
```

## 3. 核对打包输入和产物

```sh
readlink -f rockdev/rootfs.img
unsquashfs -s rockdev/rootfs.img
stat -Lc '%n %s bytes' rockdev/{rootfs,update}.img
```

`rootfs.img` 应指向 `rootfs.squashfs`，压缩算法应为 XZ。历史发布版根镜像为 49.04 MiB，完整包为 148,312,650 字节。若仍得到约 345 MiB 的 ext4，先检查 SDK 实际选中的 defconfig，再检查 `rockdev/rootfs.img` 的指向。

发布配置还会通过 [post-image 脚本](20261204/buildroot/board/rockchip/rv1126b/pack-emmc-iq.sh) 生成 `camera-emmc.tar`，用于独立 IQ 分区试验。归档内的 `parameter.proposed.txt` 仅对应模拟布局。复现上面的 141.44 MiB 整包时使用原分区表和自带 IQ 的根镜像。

## 4. 实板回归（待验证）

冷启动后执行以下检查。根挂载应为 `squashfs`、`ro`，`/userdata` 应为 `ext4`、`rw`，Wi-Fi 配置应指向持久分区。

```sh
awk '$2 == "/" || $2 == "/userdata"' /proc/mounts
readlink /etc/wpa_supplicant.conf
ls /etc/iqfiles/*.json
```

配网后重启，确认板卡按保存的配置重新联网。再核对相机出流及画质、串口、USB OTG、IMU 采集和 Recovery/OTA 升级。已有记录覆盖构建、整包解包和模拟挂载，实板结果待补录。
