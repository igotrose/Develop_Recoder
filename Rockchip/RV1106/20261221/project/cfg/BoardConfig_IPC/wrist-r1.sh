#!/bin/bash
set -eu
here=$(dirname "$(realpath "$0")")
"$here/wrist-wifi.sh"
root=${RK_PROJECT_PACKAGE_ROOTFS_DIR:?}
oem=${RK_PROJECT_PACKAGE_OEM_DIR:?}
for k in rk_dvbm video_rkcif video_rkisp phy-rockchip-csi2-dphy-hw phy-rockchip-csi2-dphy sc235hgs; do
    test -s "$oem/usr/ko/$k.ko"
done
install -m 755 "$here/S61wrist-camera" "$root/etc/init.d/"
cross=${RK_TOOLCHAIN_CROSS:?}
cc="$SDK_ROOT_DIR/tools/linux/toolchain/$cross/bin/$cross-gcc"
"$cc" -O2 -Wall -Wextra -Werror -static -s "$here/wrist-camera/r1-raw.c" -o "$root/usr/bin/r1-raw"
# Build with headers, IQ compiler and runtime library from the same RV1106 release.
aiq="$SDK_ROOT_DIR/media/isp/release_camera_engine_rkaiq_rv1106_$cross"
inc="$aiq/include/rkaiq"
incs=()
for d in . uAPI2 common xcore algos iq_parser iq_parser_v2; do
    incs+=(-isystem "$inc/$d")
done
test -s "$oem/usr/lib/librkaiq.so"
"$cc" -O2 -Wall -Wextra -Werror -DISP_HW_V32 "${incs[@]}" \
    "$here/wrist-camera/r1-isp.c" -L"$aiq/lib" -lrkaiq -lpthread -lm -ldl \
    -s -o "$root/usr/bin/r1-isp"
ln -sf r1-isp "$root/usr/bin/r1-capture"
iq=sc235hgs_ZC-XT01_default
iqout="$RK_PROJECT_OUTPUT/wrist-r1-iq"
mkdir -p "$iqout" "$oem/usr/share/iqfiles"
python3 "$here/wrist-camera/r1-iq.py" \
    "$aiq/isp_iqfiles/sc230ai_CMK-OT2115-PC1_30IRC-F16.json" "$iqout/$iq.json"
"$aiq/host/j2s4b" "$iqout/$iq.json" "$iqout/$iq.bin"
test -s "$iqout/$iq.bin"
install -m 644 "$iqout/$iq.bin" "$oem/usr/share/iqfiles/"
ln -sfn ../oem/usr/share/iqfiles "$root/etc/iqfiles"
# Package only the Linux UART client. The MCU SRAM bridge is a manual lab tool.
"$cc" -std=gnu11 -Os -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
    -Wl,--gc-sections -s "$here/wrist-imu/read.c" "$here/wrist-imu/core/icm45686.c" \
    -o "$root/usr/bin/wrist-imu"
echo 'Xingtun Wrist R1 - SPI NAND, AP6256, SC235HGS and MCU UART0' > "$root/etc/wrist-release"
