#!/bin/sh
set -eu

target_dir="$1"
test -d "$target_dir/usr/bin"

for tool in adb gdb gdbserver perf perf-6.1 perf-6.12 strace ltrace \
    dhrystone memtester stressapptest iperf wifi_ap6xxx_rftest.sh \
    brcm_patchram_plus1 rtk_hciattach rk_hciattach; do
    rm -f -- "$target_dir/usr/bin/$tool"
done

rm -f -- "$target_dir"/info/System.map-*

# The SDK's ALL_AP install step also copies Bluetooth patches and RF-test firmware.
firmware="$target_dir/usr/lib/firmware"
rm -f -- "$firmware"/BCM*.hcd "$firmware"/SYN*.hcd "$firmware"/fw_bcm*_mfg.bin
