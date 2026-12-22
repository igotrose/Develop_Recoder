#!/bin/bash
set -eu
here=$(dirname "$(realpath "$0")")
"$here/wrist-min.sh"
root=${RK_PROJECT_PACKAGE_ROOTFS_DIR:?}
oem=${RK_PROJECT_PACKAGE_OEM_DIR:?}
fw=${SDK_ROOT_DIR:?}/sysdrv/tools/board/wifi_app/AP6256
for f in cfg80211 bcmdhd; do
    test -s "$oem/usr/ko/$f.ko"
done
for f in wpa_supplicant wpa_cli; do
    test -x "$root/usr/bin/$f"
done
# The EVB helper only handles other chipsets and logs its password argument.
rm -f "$root/usr/bin/wifi_start.sh" "$root/etc/wpa_supplicant.conf"
install -d "$root/lib/firmware"
install -m 644 "$fw/fw_bcm43456c5_ag.bin" "$fw/nvram_ap6256.txt" "$root/lib/firmware/"
install -m 755 "$here/S60wrist-wifi" "$root/etc/init.d/"
echo 'Xingtun Wrist R1 - SPI NAND, AP6256, no camera or TF' > "$root/etc/wrist-release"
