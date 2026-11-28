#!/bin/sh
set -eu

if [ "${1:-}" = desktop ]; then
    if [ "$CEC_DEVICE" != off ]; then
        /usr/local/bin/cec-bridge "$CEC_DEVICE" &
    fi
    exec plasmashell -p org.kde.plasma.bigscreen
fi

export PLASMA_PLATFORM=mediacenter
export QT_FILE_SELECTORS=mediacenter
export PLASMA_DEFAULT_SHELL=org.kde.plasma.bigscreen
export QT_ENABLE_GLYPH_CACHE_WORKAROUND=1
export XDG_CONFIG_DIRS="$HOME/.config/plasma-bigscreen:${XDG_CONFIG_DIRS:-/etc/xdg}"

QT_QPA_PLATFORM=offscreen plasma-bigscreen-envmanager --apply-settings
exec kwin_wayland --drm --no-lockscreen --no-kactivities \
    --exit-with-session '/usr/local/bin/session.sh desktop'
