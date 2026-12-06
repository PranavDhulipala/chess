# syntax=docker/dockerfile:1
# chess_analyzerd in a container (track 11).
#
#   docker build -f docker/analyzerd.Dockerfile -t chesscpp/analyzerd .
#   docker compose up -d analyzerd          # see compose.yaml
#
# UNVERIFIED: written without Docker available; the release workflow
# (.github/workflows/release.yml) builds and scans it on every tag.
#
# Two stages: "build" has the compilers and -dev packages; the runtime stage
# has only what the binaries need, runs as an unprivileged user, and serves
# the analysis protocol on a Unix socket in a volume.

# Releases should pin the base image by digest, ubuntu:24.04@sha256:<digest>;
# Dependabot (.github/dependabot.yml) then proposes digest updates weekly.

# ---- build -------------------------------------------------------------------
FROM ubuntu:24.04 AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
        g++-14 cmake ninja-build git ca-certificates \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
# Release build, hardened (PIE, full RELRO, stack protector, FORTIFY, CET)
# and reproducible (paths mapped; pass the commit time as SOURCE_DATE_EPOCH).
ARG SOURCE_DATE_EPOCH=0
RUN cmake -S . -B /build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
        -DCHESSCPP_BUILD_APP=OFF -DCHESSCPP_HARDEN=ON -DCHESSCPP_REPRODUCIBLE=ON \
 && cmake --build /build \
 && cmake --install /build --prefix /opt/chesscpp --strip \
 && rm -rf /opt/chesscpp/lib/systemd /opt/chesscpp/include /opt/chesscpp/lib/cmake

# ---- runtime -----------------------------------------------------------------
FROM ubuntu:24.04 AS runtime
# stockfish: the engine the daemon drives. tini: a PID 1 that reaps zombies
# and forwards SIGTERM, so the daemon's graceful drain runs on `docker stop`.
RUN apt-get update \
 && apt-get install -y --no-install-recommends stockfish tini \
 && rm -rf /var/lib/apt/lists/* \
 && groupadd --system --gid 10001 chess \
 && useradd --system --uid 10001 --gid chess --no-create-home --shell /usr/sbin/nologin chess \
 && install -d -o chess -g chess -m 0750 /run/chess
COPY --from=build /opt/chesscpp /opt/chesscpp

USER 10001:10001
ENV CHESS_ANALYZERD_SOCKET=/run/chess/analyzerd.sock
VOLUME ["/run/chess"]

# A real end-to-end check: connect to the socket, send "ping", expect "ok".
HEALTHCHECK --interval=30s --timeout=5s --start-period=5s --retries=3 \
    CMD ["/opt/chesscpp/bin/chess_analyze", "--timeout", "3000", "ping"]

ENTRYPOINT ["/usr/bin/tini", "--", "/opt/chesscpp/sbin/chess_analyzerd"]
# --sandbox-engine: seccomp allowlist, no capabilities, no_new_privs for
# Stockfish. Works under Docker's default seccomp profile (prctl and seccomp
# are allowed). Namespaces stay off: containers usually forbid unshare().
CMD ["--engine", "/usr/games/stockfish", "--sandbox-engine"]
