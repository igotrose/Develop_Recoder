#!/bin/sh
set -eu

wifi_init="$1/usr/bin/wifibt-init.sh"
[ -f "$wifi_init" ] || exit 0

# Keep the SDK's Wi-Fi setup and skip the shared script's Bluetooth path.
if ! grep -Fq 'return 0 # BT is not available!' "$wifi_init"; then
    sed -i '/^start_bt()$/{n;a\
\treturn 0 # BT is not available!
}' "$wifi_init"
fi
if ! grep -Fq 'command -v hciconfig' "$wifi_init"; then
    sed -i '/^bt_ready()$/{n;a\
\tcommand -v hciconfig >/dev/null 2>\&1 || return 1
}' "$wifi_init"
fi
