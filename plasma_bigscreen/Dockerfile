FROM debian:forky-slim AS bridge-build

RUN apt-get update && apt-get install -y --no-install-recommends \
    gcc libc6-dev libcec-dev linux-libc-dev libwayland-bin libwayland-dev plasma-wayland-protocols
WORKDIR /build
COPY cec-bridge.c .
RUN protocol="$(find /usr/share -name fake-input.xml -print -quit)" \
    && test -n "$protocol" \
    && wayland-scanner client-header "$protocol" fake-input-client.h \
    && wayland-scanner private-code "$protocol" fake-input-protocol.c \
    && gcc -std=c17 -Wall -Wextra -Werror -O2 \
        -o cec-bridge cec-bridge.c fake-input-protocol.c -lcec -lwayland-client

FROM debian:forky-slim

ENV LANG=C.UTF-8 XCURSOR_THEME=breeze_cursors

# Strip KWin's optional real-time scheduling capability for protected containers.
RUN apt-get update && apt-get install -y --no-install-recommends \
    breeze-cursor-theme dbus-daemon fonts-dejavu-core jq kde-style-breeze kwin-wayland \
    libcap2-bin libcec8 libegl-mesa0 libgl1-mesa-dri libwayland-client0 plasma-bigscreen \
    qt6-wayland tini util-linux \
    && kwin_caps="$(getcap /usr/bin/kwin_wayland)" \
    && if [ -n "$kwin_caps" ]; then setcap -r /usr/bin/kwin_wayland; fi \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --user-group --home-dir /data/bigscreen bigscreen \
    && test -x /usr/bin/plasma-bigscreen-envmanager \
    && test -x /usr/bin/plasmashell

COPY --from=bridge-build /build/cec-bridge /usr/local/bin/cec-bridge
COPY org.homeassistant.plasma-bigscreen.cec-bridge.desktop /usr/share/applications/
COPY start.sh session.sh /usr/local/bin/
RUN chmod 755 /usr/local/bin/start.sh /usr/local/bin/session.sh

ENTRYPOINT ["/usr/bin/tini", "-g", "--", "/usr/local/bin/start.sh"]
