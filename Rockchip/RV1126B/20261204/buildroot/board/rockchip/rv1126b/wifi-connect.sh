#!/bin/sh
# Store a WPA-PSK network for both this connection and the next ifup.
set -eu
[ "$#" -eq 2 ] || { echo "Usage: wifi-connect.sh SSID PASSWORD" >&2; exit 2; }
export LC_ALL=C
ssid=$1
psk=$2
[ -n "$ssid" ] && [ "${#ssid}" -le 32 ] || exit 2
mountpoint -q /userdata || exit 1
conf=/userdata/cfg/wpa_config.conf
umask 077
mkdir -p /userdata/cfg
tmp=$(mktemp /userdata/cfg/.wpa.XXXXXX)
trap 'rm -f "$tmp"' EXIT
if [ "${#psk}" -eq 64 ]; then
    case "$psk" in *[!0123456789abcdefABCDEF]*) exit 2 ;; esac
else
    [ "${#psk}" -ge 8 ] && [ "${#psk}" -le 63 ] || exit 2
    psk=$(printf '%s\n' "$psk" | wpa_passphrase "$ssid" | sed -n 's/^[[:space:]]*psk=//p')
    [ "${#psk}" -eq 64 ] || exit 2
fi
ssid_hex=$(printf %s "$ssid" | od -An -tx1 | tr -d ' \n')
{
    sed '/^[[:space:]]*network[[:space:]]*=/,$d' /usr/share/wpa_supplicant.default.conf
    printf 'network={\n\tssid=%s\n\tpsk=%s\n\tkey_mgmt=WPA-PSK\n}\n' "$ssid_hex" "$psk"
} > "$tmp"
mv -f "$tmp" "$conf"
killall wpa_supplicant 2>/dev/null || true
sleep 1
exec wpa_supplicant -B -i wlan0 -c "$conf"
