FROM debian:forky-slim AS bridge-build

RUN apt-get update && apt-get install -y --no-install-recommends \
    gcc libc6-dev linux-libc-dev libwayland-bin libwayland-dev plasma-wayland-protocols
WORKDIR /build
COPY cec-bridge.c .
RUN protocol="$(find /usr/share -name fake-input.xml -print -quit)" \
    && test -n "$protocol" \
    && wayland-scanner client-header "$protocol" fake-input-client.h \
    && wayland-scanner private-code "$protocol" fake-input-protocol.c \
    && gcc -std=c17 -Wall -Wextra -Werror -O2 \
        -o cec-bridge cec-bridge.c fake-input-protocol.c -lwayland-client

FROM debian:forky-slim

RUN apt-get update && apt-get install -y --no-install-recommends \
    dbus-daemon fonts-dejavu-core jq kde-style-breeze kwin-wayland \
    libegl-mesa0 libgl1-mesa-dri libwayland-client0 plasma-bigscreen \
    qt6-wayland tini util-linux \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --user-group --home-dir /data/bigscreen bigscreen \
    && test -x /usr/bin/plasma-bigscreen-envmanager \
    && test -x /usr/bin/plasmashell

COPY --from=bridge-build /build/cec-bridge /usr/local/bin/cec-bridge
COPY start.sh session.sh /usr/local/bin/
RUN chmod 755 /usr/local/bin/start.sh /usr/local/bin/session.sh

ENTRYPOINT ["/usr/bin/tini", "-g", "--", "/usr/local/bin/start.sh"]
