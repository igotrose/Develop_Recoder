#!/bin/sh
# Build an additional eMMC pair from the SDK rootfs.tar under fakeroot.
set -eu

images=$(realpath "$1")
board=$(dirname "$(realpath "$0")")
work=$(mktemp -d "$images/.camera-emmc.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir "$work/tree" "$work/pair"

fakeroot -- sh -eu -c '
    export LC_ALL=C
    work=$1; board=$2; archive=$3
    tree=$work/tree
    pair=$work/pair
    tar --numeric-owner --same-owner --same-permissions --xattrs --xattrs-include="*" -xf "$archive" -C "$tree"
    test -d "$tree/etc/iqfiles" && test ! -L "$tree/etc/iqfiles"
    test -f "$tree/etc/init.d/S40rkaiq_3A"
    test ! -e "$tree/etc/init.d/S39camera-iq"
    "$board/deduplicate-iq.sh" "$tree"
    mv "$tree/etc/iqfiles" "$work/iqfiles"
    mkdir -m 0755 "$tree/etc/iqfiles"
    install -m 0755 "$board/S39camera-iq" "$tree/etc/init.d/S39camera-iq"
    (cd "$work/iqfiles"; sha256sum -- *.json) > "$pair/iq.sha256"
    grep -Eq '^/dev/root[[:space:]]+/[[:space:]]+squashfs[[:space:]]+ro,noauto' "$tree/etc/fstab"
    mksquashfs "$tree" "$pair/rootfs.squashfs" -noappend -comp xz -no-progress
    test "$(stat -c %s "$pair/rootfs.squashfs")" -le $((384 * 1024 * 1024))
    mksquashfs "$work/iqfiles" "$pair/camera_iq.squashfs" -noappend -comp xz -no-progress
    test "$(stat -c %s "$pair/camera_iq.squashfs")" -le $((64 * 1024 * 1024))
' sh "$work" "$board" "$images/rootfs.tar"

# One rename publishes both files together, including on incremental builds.
cp "$board/parameter.simulation.txt" "$work/pair/parameter.proposed.txt"
tar --sparse -cf "$work/camera-emmc.tar" -C "$work/pair" .
mv -fT "$work/camera-emmc.tar" "$images/camera-emmc.tar"
