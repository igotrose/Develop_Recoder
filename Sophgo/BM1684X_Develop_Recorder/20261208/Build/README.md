# BM1684X V26 SDK 编译与发布改动

2026-12-08 核对 `codecomplier:/home/lzx/work/SOPHGO/BM1684/v26/bsp_code`。容器 `bm1684X_v26_03_neutral_bsp` 中的工作目录是 `/workspace`。SDK 由多个 Git 仓库组成，本次从实际开发工作区取件。

| 仓库 | 归档时的基线 | 已核对的差异 |
| --- | --- | --- |
| bootloader-arm64 | `132a32d2d` | 已提交 ARM64 chroot 探测及按需准备 QEMU。工作区另有构建缓存、版本化发布、OTA 打包和 ZX 诊断集成 |
| linux-arm64 | `558ec157a` | 基线包含 RTL8211F RX 延时和 SM7M RGMII 时序改动。bmwdt.c 的心跳改动在优化快照 |
| libsophon | `ec0f636` | 构建按 SoC profile 隔离，TPU 模块随选定构建目录输出。核对时工作区干净 |
| manifests | `03ac0c5` | default.xml 固定三个源码仓库的完整 SHA。重现当日工作区还需结合三个专题的源码快照 |

## 构建时怎样使用这些改动

1. 在容器内选定 `SDK_PROFILE`、`SDK_SECURITY` 和内核配置后，加载 `bootloader-arm64/scripts/envsetup.sh`。ZX、QST、JD 的工作产物按 profile 分开；QST 加固版单列为 qst-hardened。
2. `build_rootp` 按 MD5 校验 focal 底包，将解压结果按摘要缓存，使用文件锁保护首次准备。每次构建从缓存复制独立 rootfs，支持时使用 reflink。公共和客户配置仍按步骤重新叠加；改动 BSP DEB 所带 overlay 后，需重建 DEB 和 rootfs。
3. `build_bsp [版本前缀]` 编译整套固件，`build_package [版本前缀]` 使用已准备的组件及 DEB 发布。工作目录为 `install/.work/soc_bm1684/<profile>/`，正式版本进入 `install/soc_bm1684/<profile>/<发布号>/`。发布号带北京时间，同名目录有覆盖保护。
4. `build_update sdcard|tftp|tgz` 从已有产物单独打包。标准 ZX 另支持 `build_update ota [版本前缀]`，完整构建也会生成签名 OTA。打包前要重建受源码修改影响的输入。
5. `clean_bsp <客户配置> <发布号>` 按版本清理发布目录；`clean_bsp_cache` 清理当前配置的编译缓存。两者作用范围可在归档的 envsetup.sh 中核对。

[源码快照](V26-SDK源码快照.tar.gz) 包含工作区版 envsetup.sh、product_profiles.sh、profile 回归测试、SDK 说明和 repo manifests，包内路径相对 bsp_code。OTA 专用的 env.sh 位于 [OTA 快照](../OTA/README.md)。完整环境、原厂 DEB 准备步骤和产物检查见 [SDK 构建说明](SDK构建说明.md)。

本次只读归档。服务器工作目录中已有编译中间件，尚未据此确认 12 月 8 日整套固件发布成功。


## 当日提交与同步结果

编译服务器使用本地 Git 源。BSP 改动已提交到 `sdk/v26` 并快进到集成分支 `SS-SE7-ZX`。要复现本次源码，在上面的服务器路径使用 manifests 提交 `297b56ff789c379c78410c8fdc1cf39374a9be35` 的 `default.xml`。

| 清单项目 | 固定提交 | 本次内容 |
| --- | --- | --- |
| bootloader-arm64 | `f9cacfc35` | 版本化构建、Depthgo DEB 集成与缓存、ZX 配置及 OTA 脚本链接 |
| linux-arm64 | `f00ea4dc5` | 按板级启动策略启用用户态健康心跳，控制看门狗喂狗 |
| libsophon | `ec0f636` | 沿用已有版本 |
| extdrv/depthgo-ops | `50d5f60` | 固定现场诊断及心跳状态记录版本 |
| extdrv/depthgo-ota | `5fb6ace` | 签名打包及设备端校验标准 ZX 的 profile，软件包版本为 1.0.0-2 |

在同服务器独立检出目录 `repo-SS-SE7-ZX` 执行 `repo sync -c -j3 --no-tags --no-clone-bundle` 成功，逐项比对五个项目的 HEAD 均与清单相符，OTA 脚本链接可解析。上文三个专题的压缩包保留提交前的归档现场。

构建容器中通过 7 项产品配置测试、8 项 Depthgo 测试、DEB 缓存与发布复用测试，以及 OTA 签名、暂存、试启动、确认与回退的模拟测试。本次未执行整套固件构建或实板升级。
