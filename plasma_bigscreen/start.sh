#!/bin/sh
set -eu

export HOME=/data/bigscreen
export XDG_RUNTIME_DIR=/run/bigscreen
export XDG_SESSION_TYPE=wayland
export XDG_CURRENT_DESKTOP=KDE
export DESKTOP_SESSION=plasma-bigscreen
export KDE_FULL_SESSION=true
export QT_QPA_PLATFORM=wayland

install -d -m 0700 -o bigscreen -g bigscreen "$HOME" "$XDG_RUNTIME_DIR"
unset DISPLAY WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS DBUS_SYSTEM_BUS_ADDRESS

CEC_DEVICE=$(jq -er '.cec_device // "auto"' /data/options.json)
case "$CEC_DEVICE" in
    auto|cec0|cec1|off) ;;
    *) echo "Invalid cec_device value: $CEC_DEVICE" >&2; exit 1 ;;
esac
export CEC_DEVICE
CEC_DEBUG=$(jq -r 'if .cec_debug then "1" else "0" end' /data/options.json)
export CEC_DEBUG
CEC_OK_HOLD_NAVIGATION=$(jq -r 'if .cec_ok_hold_navigation then "1" else "0" end' /data/options.json)
export CEC_OK_HOLD_NAVIGATION

set -- /dev/dri/card[0-9]*
if [ ! -c "$1" ]; then
    echo "No DRM graphics devices found. Check that Raspberry Pi KMS is enabled." >&2
    exit 1
fi

for status in /sys/class/drm/card*-HDMI-A-*/status; do
    [ -r "$status" ] || continue
    printf '%s: %s\n' "$(basename "$(dirname "$status")")" "$(cat "$status")"
done

# Use host device group IDs, which can differ from Debian's group IDs.
groups=$(
    for device in /dev/dri/card[0-9]* /dev/dri/renderD* /dev/cec[01]; do
        [ -c "$device" ] && stat -c '%g' "$device"
    done | sort -nu | paste -sd,
)

echo "Starting Plasma Bigscreen on the Pi's HDMI output."
exec setpriv --reuid=bigscreen --regid=bigscreen --groups "$groups" \
    dbus-run-session -- /usr/local/bin/session.sh
