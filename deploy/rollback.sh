#!/usr/bin/env bash
# deploy/rollback.sh: deploy, roll back and inspect chess_server releases with
# Docker Compose, gated on readiness (/api/ready).
#
# UNVERIFIED: not run (no Docker available). Checked with `bash -n` and
# exercised end to end with --dry-run only.
#
# Usage:
#   deploy/rollback.sh [--dry-run] deploy <version>   deploy, wait for ready, auto-roll back if never ready
#   deploy/rollback.sh [--dry-run] rollback           go back to the previous recorded version
#   deploy/rollback.sh [--dry-run] adopt <version>    record the version already running (first use)
#   deploy/rollback.sh [--dry-run] status             history, container state, readiness, version
#   deploy/rollback.sh current                        print the current recorded version
#
# Release history: an append-only, tab-separated log in deploy/.release-history
#   <UTC time> <action> <version> <result>
# Replaying it gives a stack of releases: a successful deploy or adopt pushes
# its version, a successful rollback pops the top. "current" is the top,
# "previous" the one below it. Failed deploys are logged but never pushed.
#
# Environment:
#   DOCKER                 docker command (default: docker; e.g. "podman" or "sudo docker")
#   CHESS_COMPOSE_FILES    compose files, colon-separated (default: deploy/compose.yaml)
#                          (deploy/compose.yaml builds track 11's docker/server.Dockerfile as chesscpp/server)
#   CHESS_PORT             host port of chess_server (default: 7878)
#   READY_URL              readiness URL (default: http://127.0.0.1:$CHESS_PORT/api/ready)
#   READY_CHECK            http (poll READY_URL with curl) or health (container
#                          health check); default: http if curl exists, else health
#   READY_TIMEOUT_S        how long to wait for ready (default: 90)
#   POLL_INTERVAL_S        seconds between polls (default: 2)
#   RELEASE_HISTORY        history file (default: deploy/.release-history,
#                          or deploy/.release-history.dry-run with --dry-run)
#   DRY_RUN_READY          with --dry-run, the simulated readiness answer:
#                          "1" ready (default), "0" never ready, or a
#                          space-separated list of versions that come up ready
#
# Exit codes: 0 success; 1 usage error or deploy failed (rolled back);
#             2 the rollback itself failed (page a human).

set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
SERVICE=chess_server

DRY_RUN=0
DOCKER=${DOCKER:-docker}
CHESS_COMPOSE_FILES=${CHESS_COMPOSE_FILES:-$SCRIPT_DIR/compose.yaml}
CHESS_PORT=${CHESS_PORT:-7878}
READY_URL=${READY_URL:-http://127.0.0.1:${CHESS_PORT}/api/ready}
VERSION_URL=${VERSION_URL:-http://127.0.0.1:${CHESS_PORT}/api/version}
READY_TIMEOUT_S=${READY_TIMEOUT_S:-90}
POLL_INTERVAL_S=${POLL_INTERVAL_S:-2}
DRY_RUN_READY=${DRY_RUN_READY:-1}
if [[ -z ${READY_CHECK:-} ]]; then
    if command -v curl >/dev/null 2>&1; then READY_CHECK=http; else READY_CHECK=health; fi
fi

log()  { printf '[rollback.sh %s] %s\n' "$(date -u +%H:%M:%S)" "$*" >&2; }
die()  { log "error: $*"; exit 1; }

usage() {
    sed -n '/^# Usage:/,/^# Release history/p' "${BASH_SOURCE[0]}" | sed '$d; s/^# \{0,1\}//'
}

# --- command plumbing --------------------------------------------------------

read -r -a DOCKER_CMD <<<"$DOCKER"
COMPOSE_ARGS=()
IFS=':' read -r -a _files <<<"$CHESS_COMPOSE_FILES"
for f in "${_files[@]}"; do COMPOSE_ARGS+=(-f "$f"); done

# Run a command, or print it with --dry-run.
run() {
    if ((DRY_RUN)); then
        printf '+'; printf ' %q' "$@"; printf '\n'
    else
        "$@"
    fi
}

compose() { run "${DOCKER_CMD[@]}" compose "${COMPOSE_ARGS[@]}" "$@"; }

# Start (or recreate) only chess_server at the given image version. --no-deps:
# leave postgres/prometheus/grafana alone. Compose stops the old container
# with SIGTERM and waits up to stop_grace_period (30s) while it drains.
start_version() {
    local version=$1
    log "starting $SERVICE at version $version"
    run env CHESS_SERVER_VERSION="$version" \
        "${DOCKER_CMD[@]}" compose "${COMPOSE_ARGS[@]}" up -d --no-deps "$SERVICE"
}

# --- readiness gate ----------------------------------------------------------

ready_once() {
    case $READY_CHECK in
        http)
            local code
            code=$(curl -s -o /dev/null -w '%{http_code}' --max-time 3 "$READY_URL" || true)
            [[ $code == 200 ]]
            ;;
        health)
            local health
            health=$("${DOCKER_CMD[@]}" compose "${COMPOSE_ARGS[@]}" ps --format '{{.Health}}' "$SERVICE" 2>/dev/null || true)
            [[ $health == healthy ]]
            ;;
        *) die "READY_CHECK must be http or health, not '$READY_CHECK'" ;;
    esac
}

# Wait until chess_server is ready or READY_TIMEOUT_S passes.
wait_ready() {
    local version=$1
    if ((DRY_RUN)); then
        printf '+ wait up to %ss for %s (%s check)\n' "$READY_TIMEOUT_S" \
            "$([[ $READY_CHECK == http ]] && echo "$READY_URL" || echo "health of $SERVICE")" "$READY_CHECK"
        local ok=0
        case " $DRY_RUN_READY " in
            " 1 ") ok=1 ;;
            " 0 ") ok=0 ;;
            *" $version "*) ok=1 ;;
        esac
        if ((ok)); then log "(dry run) $version reports ready"; return 0; fi
        log "(dry run) $version never became ready"; return 1
    fi

    local deadline=$((SECONDS + READY_TIMEOUT_S))
    log "waiting up to ${READY_TIMEOUT_S}s for $SERVICE $version to be ready ($READY_CHECK check)"
    while ((SECONDS < deadline)); do
        if ready_once; then
            log "$SERVICE $version is ready"
            check_version "$version"
            return 0
        fi
        sleep "$POLL_INTERVAL_S"
    done
    log "$SERVICE $version did not become ready within ${READY_TIMEOUT_S}s"
    if [[ $READY_CHECK == http ]]; then
        log "last /api/ready answer: $(curl -s --max-time 3 "$READY_URL" || echo '(no answer)')"
    fi
    return 1
}

# Best effort: warn if /api/version does not mention the version we deployed.
check_version() {
    local version=$1 body
    command -v curl >/dev/null 2>&1 || return 0
    body=$(curl -s --max-time 3 "$VERSION_URL" || true)
    if [[ $body != *"$version"* ]]; then
        log "warning: /api/version does not mention $version: ${body:-(no answer)}"
    fi
}

# --- release history ---------------------------------------------------------

record() { # action version result
    ((DRY_RUN)) && log "(dry run) recording to $HISTORY_FILE"
    printf '%s\t%s\t%s\t%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$1" "$2" "$3" >>"$HISTORY_FILE"
}

# Print the release stack, oldest first, one version per line.
release_stack() {
    [[ -f $HISTORY_FILE ]] || return 0
    awk -F'\t' '
        $4 != "ok" { next }
        $2 == "deploy" || $2 == "adopt" { if (n == 0 || s[n] != $3) s[++n] = $3; next }
        $2 == "rollback"                { if (n > 0) n--; next }
        END { for (i = 1; i <= n; i++) print s[i] }
    ' "$HISTORY_FILE"
}

current_version()  { release_stack | tail -n 1; }
previous_version() { release_stack | awk '{ v[NR] = $0 } END { if (NR >= 2) print v[NR - 1] }'; }

# --- subcommands -------------------------------------------------------------

valid_version() { [[ $1 =~ ^[A-Za-z0-9_][A-Za-z0-9_.-]{0,127}$ ]]; }

cmd_deploy() {
    local version=${1:-}
    [[ -n $version ]] || die "deploy needs a version, e.g. deploy 0.3.1"
    valid_version "$version" || die "'$version' is not a valid image tag"
    local current
    current=$(current_version)
    log "deploy $version (current: ${current:-none recorded})"
    [[ $version == "$current" ]] && log "note: $version is already current; redeploying it"

    start_version "$version"
    if wait_ready "$version"; then
        record deploy "$version" ok
        log "deployed $version"
        return 0
    fi

    record deploy "$version" failed
    if [[ -z $current || $current == "$version" ]]; then
        log "no earlier version to roll back to; $SERVICE is left at $version (NOT READY)"
        log "look at: $(printf '%q ' "${DOCKER_CMD[@]}")compose logs $SERVICE"
        exit 2
    fi
    log "automatic rollback: $version -> $current"
    start_version "$current"
    if wait_ready "$current"; then
        record auto-rollback "$current" ok
        log "rolled back to $current; deploy of $version FAILED"
        exit 1
    fi
    record auto-rollback "$current" failed
    log "ROLLBACK TO $current ALSO FAILED: page a human (docs/ops/runbook-rollback.md)"
    exit 2
}

cmd_rollback() {
    local current previous
    current=$(current_version)
    previous=$(previous_version)
    [[ -n $previous ]] || die "no previous version recorded in $HISTORY_FILE (current: ${current:-none})"
    log "rollback $current -> $previous"
    start_version "$previous"
    if wait_ready "$previous"; then
        record rollback "$previous" ok
        log "rolled back to $previous"
        return 0
    fi
    record rollback "$previous" failed
    log "ROLLBACK TO $previous FAILED: page a human (docs/ops/runbook-rollback.md)"
    exit 2
}

cmd_adopt() {
    local version=${1:-}
    [[ -n $version ]] || die "adopt needs the version that is running now"
    valid_version "$version" || die "'$version' is not a valid image tag"
    record adopt "$version" ok
    log "recorded $version as current (nothing was started)"
}

cmd_status() {
    local current previous
    current=$(current_version)
    previous=$(previous_version)
    printf 'current:  %s\nprevious: %s\nhistory:  %s\n' "${current:-none}" "${previous:-none}" "$HISTORY_FILE"
    if [[ -f $HISTORY_FILE ]]; then
        printf '\nlast releases:\n'
        tail -n 10 "$HISTORY_FILE" | sed 's/^/  /'
    fi
    printf '\n'
    compose ps "$SERVICE" || true
    if ((DRY_RUN)); then
        printf '+ curl %q\n+ curl %q\n' "$READY_URL" "$VERSION_URL"
    elif command -v curl >/dev/null 2>&1; then
        printf '\nready:   %s\n' "$(curl -s --max-time 3 "$READY_URL" || echo '(no answer)')"
        printf 'version: %s\n' "$(curl -s --max-time 3 "$VERSION_URL" || echo '(no answer)')"
    fi
}

# --- main --------------------------------------------------------------------

args=()
for a in "$@"; do
    case $a in
        --dry-run) DRY_RUN=1 ;;
        -h | --help) usage; exit 0 ;;
        *) args+=("$a") ;;
    esac
done
set -- "${args[@]+"${args[@]}"}"

if ((DRY_RUN)); then
    HISTORY_FILE=${RELEASE_HISTORY:-$SCRIPT_DIR/.release-history.dry-run}
else
    HISTORY_FILE=${RELEASE_HISTORY:-$SCRIPT_DIR/.release-history}
fi

[[ $# -ge 1 ]] || { usage; exit 1; }
sub=$1; shift

# One deploy at a time.
if [[ $sub != current && $sub != status ]] && command -v flock >/dev/null 2>&1; then
    exec 9>>"$HISTORY_FILE.lock"
    flock -n 9 || die "another rollback.sh is running (lock: $HISTORY_FILE.lock)"
fi

case $sub in
    deploy)   cmd_deploy "$@" ;;
    rollback) cmd_rollback ;;
    adopt)    cmd_adopt "$@" ;;
    status)   cmd_status ;;
    current)  current_version ;;
    *)        usage; die "unknown command '$sub'" ;;
esac
