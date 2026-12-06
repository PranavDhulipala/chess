# syntax=docker/dockerfile:1
# chess_server (track 8) in a container (track 11).
#
#   docker build -f docker/server.Dockerfile -t chesscpp/server .
#   docker run -p 7878:7878 -v chess-data:/var/lib/chess chesscpp/server
#   curl http://127.0.0.1:7878/api/live
#
# UNVERIFIED: written without Docker available; the release workflow
# (.github/workflows/release.yml) builds, scans and smoke-tests it on every tag.
#
# Releases should pin the base image by digest, ubuntu:24.04@sha256:<digest>;
# Dependabot (.github/dependabot.yml) then proposes digest updates weekly.

# ---- build -------------------------------------------------------------------
FROM ubuntu:24.04 AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
        g++-14 cmake ninja-build git ca-certificates \
        libasio-dev libssl-dev nlohmann-json3-dev libsqlite3-dev libpqxx-dev \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
# Hardened and reproducible, like the .deb (pass the commit time as SOURCE_DATE_EPOCH).
ARG SOURCE_DATE_EPOCH=0
RUN cmake -S . -B /build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
        -DCHESSCPP_BUILD_APP=OFF -DCHESSCPP_HARDEN=ON -DCHESSCPP_REPRODUCIBLE=ON \
 && cmake --build /build --target chess_server chess_client \
 && install -D -s /build/src/net/chess_server /opt/chesscpp/bin/chess_server \
 && install -D -s /build/src/net/chess_client /opt/chesscpp/bin/chess_client

# ---- runtime -----------------------------------------------------------------
FROM ubuntu:24.04 AS runtime
# Only the shared libraries the server links: OpenSSL, SQLite and libpqxx (libstdc++
# and libc are in the base image). tini: PID 1 that forwards SIGTERM, so the
# server's clean shutdown (stop accepting, close sessions) runs on `docker stop`.
RUN apt-get update \
 && apt-get install -y --no-install-recommends libssl3t64 libsqlite3-0 libpqxx-7.8t64 tini \
 && rm -rf /var/lib/apt/lists/* \
 && groupadd --system --gid 10001 chess \
 && useradd --system --uid 10001 --gid chess --no-create-home --shell /usr/sbin/nologin chess \
 && install -d -o chess -g chess -m 0750 /var/lib/chess
COPY --from=build /opt/chesscpp /opt/chesscpp

USER 10001:10001
VOLUME ["/var/lib/chess"]
# 7878: binary protocol + HTTP + WebSocket on one port; 7879: the same over TLS
# (only when a certificate and key are given, see compose.yaml).
EXPOSE 7878 7879

# GET /api/live must answer 200: the HTTP stack, the game service and the
# event loop all work. bash's /dev/tcp needs no curl in the image.
HEALTHCHECK --interval=30s --timeout=5s --start-period=5s --retries=3 \
    CMD ["bash", "-c", "exec 3<>/dev/tcp/127.0.0.1/7878 && printf 'GET /api/live HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: close\\r\\n\\r\\n' >&3 && head -n1 <&3 | grep -q ' 200 '"]

ENTRYPOINT ["/usr/bin/tini", "--", "/opt/chesscpp/bin/chess_server"]
# --bind 0.0.0.0: inside a container, loopback is unreachable from outside;
# the host decides what is exposed (compose.yaml publishes on 127.0.0.1 only).
CMD ["--bind", "0.0.0.0", "--port", "7878", "--db", "/var/lib/chess/games.db"]
