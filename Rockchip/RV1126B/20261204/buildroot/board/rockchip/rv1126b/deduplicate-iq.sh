#!/bin/sh
set -eu

# This hook runs on each private image tree, after rsync from target.
iq_dir="$1/etc/iqfiles"
for alias in "$iq_dir"/*_default_default.json; do
    [ -f "$alias" ] && [ ! -L "$alias" ] || continue
    sensor=${alias%_default_default.json}
    for variant in "${sensor}"_*.json; do
        [ "$alias" != "$variant" ] && [ -f "$variant" ] && [ ! -L "$variant" ] || continue
        [ "$(stat -c '%a:%u:%g' "$alias")" = "$(stat -c '%a:%u:%g' "$variant")" ] || continue
        if cmp -s "$alias" "$variant"; then
            if [ ! "$alias" -ef "$variant" ]; then
                ln -f -- "$variant" "$alias"
            fi
            break
        fi
    done
done
