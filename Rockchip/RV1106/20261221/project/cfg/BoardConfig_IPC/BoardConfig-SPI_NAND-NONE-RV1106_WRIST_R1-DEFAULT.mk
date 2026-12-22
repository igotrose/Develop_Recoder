#!/bin/bash
export RK_ARCH=arm
export RK_CHIP=rv1106
export RK_TOOLCHAIN_CROSS=arm-rockchip830-linux-uclibcgnueabihf
export RK_BOOT_MEDIUM=spi_nand
export RK_UBOOT_DEFCONFIG=rv1106_defconfig
export RK_UBOOT_DEFCONFIG_FRAGMENT=wrist-r1.config
export RK_KERNEL_DEFCONFIG=rv1106_defconfig
export RK_KERNEL_DEFCONFIG_FRAGMENT="rv1106-evb.config rv1106-wrist-wifi.config rv1106-wrist-camera.config"
export RK_KERNEL_DTS=rv1106g-xingtun-wrist-r1-camera.dts
export RK_BOOTARGS_CMA_SIZE="32M"
export RK_PARTITION_CMD_IN_ENV="256K(env),256K@256K(idblock),256K(uboot),8M(boot),32M(rootfs),32M(oem),32M(userdata),-(media)"
export RK_PARTITION_FS_TYPE_CFG=rootfs@IGNORE@ubifs,oem@/oem@ubifs,userdata@/userdata@ubifs
export RK_BUILD_APP_TO_OEM_PARTITION=y
export RK_PRE_BUILD_OEM_SCRIPT=wrist-r1.sh
export RK_ENABLE_GDB=n
export RK_ENABLE_WIFI=y
export RK_ENABLE_WIFI_CHIP=AP6XXX
