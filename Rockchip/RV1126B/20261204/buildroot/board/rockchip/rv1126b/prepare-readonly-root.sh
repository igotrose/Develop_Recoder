#!/bin/sh
set -eu
root=$1
board=$(dirname "$(realpath "$0")")
fstab="$root/etc/fstab"
# The common Rockchip hook emits 'auto' for SquashFS and inherits the old options.
test "$(awk '$2 == "/" && $1 !~ /^#/ { n++ } END { print n+0 }' "$fstab")" -eq 1
sed -i -E 's|^[^#[:space:]]+[[:space:]]+/[[:space:]].*$|/dev/root / squashfs ro,noauto 0 0|' "$fstab"
install -m 0755 "$board/S01persistent-state" "$root/etc/init.d/S01persistent-state"
install -m 0755 "$board/wifi-connect.sh" "$root/usr/bin/wifi-connect.sh"
if [ "$(readlink "$root/etc/wpa_supplicant.conf" || true)" != /userdata/cfg/wpa_config.conf ]; then
    install -m 0600 "$root/etc/wpa_supplicant.conf" "$root/usr/share/wpa_supplicant.default.conf"
    ln -sfn /userdata/cfg/wpa_config.conf "$root/etc/wpa_supplicant.conf"
fi
test -f "$root/usr/share/wpa_supplicant.default.conf"
if [ "$(readlink "$root/etc/dropbear" || true)" = /var/run/dropbear ]; then
    ln -sfn /userdata/system/dropbear "$root/etc/dropbear"
fi
if [ ! -e "$root/data" ] && [ ! -L "$root/data" ]; then
    ln -s userdata "$root/data"
fi
