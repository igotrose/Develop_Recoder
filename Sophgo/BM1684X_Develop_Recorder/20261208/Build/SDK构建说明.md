# BM1684 v26 SDK 固件构建说明

本文针对当前 SDK 的单分支、多客户构建方式。所有命令默认在现有 Docker
构建容器内、SDK 根目录 `bsp_code/` 执行；使用 Bash。

管理的源码仓库为 `bootloader-arm64` 和 `linux-arm64`，日常分支均为
`sdk/v26`。libsophon 使用原厂预编译 DEB，不需要编译其源码。

## 1. 构建目录与环境

SDK 目录应包含：

```text
bsp_code/
├── bootloader-arm64/
├── linux-arm64/
├── libsophon/                       # 保留原目录，本流程不编译
├── gcc-linaro-6.3.1-2017.05-x86_64_aarch64-linux-gnu/
├── distro/
│   └── distro_focal.tgz              # 基础 rootfs 压缩包，不要手动解压
├── sophon_app_debs/                  # 原厂 libsophon、FFmpeg、OpenCV DEB
└── install/                         # 构建输出
```

先进入 SDK 根目录，确认源码分支和状态：

```bash
git -C bootloader-arm64 status --short --branch
git -C linux-arm64 status --short --branch
```

两个仓库应位于 `sdk/v26`。已有改动需要先确认内容，发布构建应固定两个仓库
的提交号。旧的 `archive/*` 分支用于追溯，DDR 测试分支不属于日常构建。

完整打包需要容器支持 sudo、ARM64 chroot、QEMU 用户态执行，以及镜像打包
所需的挂载和 loop 设备权限。沿用已经配置好的 SDK 构建容器；普通无特权
容器即使能交叉编译，也可能在 rootfs 或 SD/TFTP 打包时失败。

若构建容器尚未安装依赖，在容器内执行：

```bash
sudo apt update
sudo apt install build-essential git bison flex bc rsync kmod cpio sudo \
  uuid-dev cmake libssl-dev fakeroot dpkg-dev device-tree-compiler \
  u-boot-tools libxml2-dev debootstrap qemu-user-static kpartx \
  python3 python3-pip file
```

若工具链或基础镜像缺失，可使用原有 SDK 下载方式：

```bash
python3 -m pip install dfss -i https://pypi.tuna.tsinghua.edu.cn/simple --upgrade
python3 -m dfss --dflag=gcc_linaro_6.3.1
python3 -m dfss --dflag=distro_focal_28ad82b4cf01327b1f81d3d193923424
```

将下载的工具链解压到上面的目录；基础镜像改名为
`distro/distro_focal.tgz`。当前脚本默认检查其 MD5 为：

```text
28ad82b4cf01327b1f81d3d193923424
```

可提前执行 `md5sum distro/distro_focal.tgz` 检查。

## 固件交付目录

初始化环境后执行 `build_bsp test`，完整固件发布到 `install/soc_bm1684/<SDK_BUILD_PROFILE>/test-YYYYMMDD-HHMMSS/`。
其中 `sdcard/`、`tftp/` 为刷机包，`images/` 存放本机型的独立镜像，根目录保留 `bsp_update.tgz` 和 `sdk-manifest.txt`。标准 ZX 另含签名升级包 `ota/`。分步编译用 `build_package test` 发布同样的目录；省略版本号时自动使用北京时间，格式为 `<客户配置>-v26-YYYYMMDD-HHMMSS`。
重复版本会被拒绝。`clean_bsp <客户配置> <版本号>` 清理该版本的发布目录；`clean_bsp_cache` 单独清理当前配置的编译缓存。中间产物及 DEB 暂存于 `$OUTPUT_DIR`，即 `install/.work/soc_bm1684/<SDK_BUILD_PROFILE>/`。历史目录保留，后续构建按新目录写入。

## 2. 选择客户和安全模式

| 固件 | SDK_PROFILE | SDK_SECURITY | 固件版本父目录 |
| --- | --- | --- | --- |
| ZX 普通版 | `zx` | `standard` | `install/soc_bm1684/zx/` |
| QST 普通版 | `qst` | `standard` | `install/soc_bm1684/qst/` |
| JD 普通版 | `jd` | `standard` | `install/soc_bm1684/jd/` |
| QST 加固版 | `qst` | `hardened` | `install/soc_bm1684/qst-hardened/` |

`SDK_PROFILE` 选择客户软件、HDMI/UI 包和 rootfs 配置；硬件 DTB 由已有板级
识别机制选择。`PRODUCT` 保留原厂产品选择含义，不填写客户名。本说明使用
`CHIP=bm1684`、`DISTRO=focal`、空 `PRODUCT` 和 `KERNEL_VARIANT=normal`。

每次切换客户或安全模式，建议打开新 Bash，重新导出变量并 source 环境。
各客户按顺序构建，避免同时操作共享的源码和打包工具目录。

## 3. 构建普通版固件

下面以 ZX 为例；构建 QST 或 JD 时，只需将 `SDK_PROFILE` 改为 `qst` 或 `jd`。

### 3.1 初始化环境

```bash
export CHIP=bm1684 DEBUG=0 DISTRO=focal PRODUCT=
export SDK_PROFILE=zx SDK_SECURITY=standard
export KERNEL_VARIANT=normal SDK_JOBS=8
source bootloader-arm64/scripts/envsetup.sh

printf 'profile=%s security=%s\noutput=%s\ndebs=%s\n' \
  "$SDK_PROFILE" "$SDK_SECURITY" "$OUTPUT_DIR" "$DEB_INSTALL_DIR"
```

确认打印的客户和输出目录正确。`SDK_JOBS` 是并行编译数，内存不足时可调小。
必须使用 `source`，这样后面的构建函数才会进入当前 shell。

### 3.2 编译 BSP

```bash
build_bsp_without_package
```

该步骤编译 U-Boot、TF-A、Linux Image/DTB/模块和 ramdisk，并生成内核及 BSP
相关 DEB、启动归档和 manifest。它不构建 libsophon，也尚未生成完整 Ubuntu
系统镜像。确认命令成功后再进入下一步。

### 3.3 准备预编译包并打包完整系统

当前 SDK 的 `sophon_app_debs/` 已存放六个预编译 DEB：libsophon 运行及开发包、
FFmpeg 运行及开发包、OpenCV 运行及开发包。当前目录中的版本分别是 libsophon
0.5.3、FFmpeg/OpenCV 0.15.0；此处仅说明文件现状，最终仍需确认它们与所用
基础镜像、内核和应用兼容，特别是 libsophon 内核模块的 vermagic。

将配套的一组包复制到当前 profile 的目录，再打包：

```bash
mkdir -p "$DEB_INSTALL_DIR" &&
cp -- sophon_app_debs/sophon-soc-libsophon*.deb \
  sophon_app_debs/sophon-mw-soc-sophon-ffmpeg*.deb \
  sophon_app_debs/sophon-mw-soc-sophon-opencv*.deb \
  "$DEB_INSTALL_DIR/" &&
build_package
```

每类包保留一个选定版本，避免在 `bsp-debs/` 中混放多个版本。
这里只复制 DEB；`sophon_app_debs/sophon_debs.sh` 是安装工具，构建固件不需要
在构建主机上执行它。

`build_package` 依次构建完整 rootfs、升级归档、SD 卡和 TFTP 安装文件。
rootfs 构建会重新创建当前 profile 的 `$OUTPUT_DIR/rootfs`，不要在其中保存
需要长期保留的手工改动。JD 打包还需要访问 Ubuntu 软件源安装额外依赖。

## 4. 构建 QST 加固版

### 4.1 创建外部凭据文件

在构建容器中执行以下命令，交互输入 root 和 linaro 的密码：

```bash
python3 bootloader-arm64/scripts/qst_credentials.py create /run/qst-security.credentials
```

两个密码应不同，长度至少 12 个字符。工具保存加盐 SHA-512 哈希，文件必须
位于 SDK 之外，权限为 0600 或 0400。已有受控凭据文件也可只读挂载到容器。
`create` 不覆盖已存在的文件；复用时直接指定现有文件。

### 4.2 初始化并构建

```bash
export CHIP=bm1684 DEBUG=0 DISTRO=focal PRODUCT=
export SDK_PROFILE=qst SDK_SECURITY=hardened
export KERNEL_VARIANT=normal SDK_JOBS=8
export SDK_SECURITY_CREDENTIALS_FILE=/run/qst-security.credentials
source bootloader-arm64/scripts/envsetup.sh
build_bsp_without_package
```

BSP 编译成功后，按第 3.3 节的命令复制预编译 DEB 并运行 `build_package`。
此时 `$DEB_INSTALL_DIR` 自动指向 `install/.work/soc_bm1684/qst-hardened/bsp-debs/`。

打包过程中会在新 rootfs 内安装 fail2ban 等依赖并应用安全策略。默认需要
Ubuntu 软件源可访问；可在 `build_package` 前设置构建专用镜像源，例如：

```bash
export SDK_SECURITY_APT_MIRROR=https://mirrors.tuna.tsinghua.edu.cn/ubuntu-ports
```

离线安装安全依赖时，设置 `SDK_SECURITY_DEB_DIR` 为包含 fail2ban、
python3-systemd、iptables 及全部缺失依赖 ARM64/all DEB 的目录。依赖不全会
打包失败；JD 等其他安装步骤所需的联网依赖需另行准备。

安全版使用独立输出目录。首次验收应使用 SD 完整烧录，保留串口连接；SSH
端口为 58222，仅允许 linaro，root 保留串口密码登录。凭据文件不应放进 Git
或发布目录；容器销毁后 `/run` 内文件可能消失，复用密码时需单独保管。
完整策略及板端验收见 [QST 安全加固说明](qst-security.md)。

## 5. 查看产物和记录版本

在已经初始化构建环境的 shell 中执行：

```bash
printf '%s\n' "$OUTPUT_DIR"
ls -lh "$OUTPUT_DIR"
cat "$OUTPUT_DIR/sdk-manifest.txt"
git -C bootloader-arm64 rev-parse HEAD
git -C linux-arm64 rev-parse HEAD
sha256sum "$DEB_INSTALL_DIR"/sophon-soc-libsophon*.deb \
  "$DEB_INSTALL_DIR"/sophon-mw-soc-sophon-ffmpeg*.deb \
  "$DEB_INSTALL_DIR"/sophon-mw-soc-sophon-opencv*.deb
```

常见输出包括 `Image`、DTB、`fip.bin`、SPI 固件、`boot.tgz`、`recovery.tgz`、
rootfs 相关归档、`bsp-debs/`、`sdcard/` 和 `tftp/`；以实际成功打包输出为准。
不要将旧的 `install/soc_bm1684/` 根目录产物与新的 profile 子目录混用。

发布记录应包含客户、安全模式、两个源码提交号、基础镜像 MD5、预编译包版本
和 SHA-256，以及板端验收结果。manifest 内的 libsophon 源码提交号不能代替
实际使用的预编译 DEB 信息。

## 6. 检查与故障定位

主机侧检查可独立执行，不编译固件：

```bash
PYTHONDONTWRITEBYTECODE=1 python3 bootloader-arm64/scripts/tests/test_product_profiles.py
PYTHONDONTWRITEBYTECODE=1 python3 bootloader-arm64/scripts/tests/test_qst_security.py
```

| 现象 | 检查项 |
| --- | --- |
| 找不到构建函数 | 确认在同一个 Bash 中 source 了 `envsetup.sh` |
| 客户或输出目录不对 | 新 shell 中重新设置 profile/security 后 source |
| 基础镜像 MD5 不匹配 | 检查 `distro/distro_focal.tgz` 是否为配套镜像 |
| chroot 报 Exec format error | 检查容器 ARM64 QEMU 执行环境 |
| SD/TFTP 打包挂载失败 | 检查容器挂载、loop 设备权限和 sudo |
| 缺少 libsophon 或多媒体 DEB | 检查当前 `$DEB_INSTALL_DIR`，不要复制到其他客户目录 |
| 加固版拒绝构建 | 检查 qst/focal/空 PRODUCT，以及外部凭据文件权限与格式 |
| apt 下载或安装失败 | 检查软件源、网络和离线包依赖是否完整 |

主机测试和交叉编译通过后，仍需在目标板确认 DTB、网络、串口、DI/DO、
4/5G 拨号、HDMI/UI、TPU/视频业务及升级流程。QST 加固版还需验证 SSH、sudo、
串口 root、重启保持和 fail2ban 实际封禁效果。
