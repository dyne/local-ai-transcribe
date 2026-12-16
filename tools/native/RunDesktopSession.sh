#!/usr/bin/env bash
set -Eeuo pipefail
if [[ ${1-} == --help ]]; then
    printf '%s\n' 'Usage: RunDesktopSession.sh ABS_TEST_BINARY NEW_EVIDENCE_DIRECTORY [ABS_PACKAGED_APPLICATION]'
    exit 0
fi
if [[ ( $# != 2 && $# != 3 ) || ! -x $1 || -e $2 || ( $# == 3 && ! -x $3 ) ]]; then
    printf '%s\n' 'Supply an executable application-test and a new evidence directory.' >&2
    exit 2
fi
for required in Xvfb timeout; do
    if ! command -v "$required" >/dev/null; then
        printf 'Missing native-session prerequisite: %s\n' "$required" >&2
        exit 2
    fi
done
binary=$1
evidence=$2
mkdir -p -- "$evidence"
display_pid=
display_number=null
ready=false
probe_attempts=0
started=$(date -u +%FT%TZ)
ready_at=
stage=starting-display
# Invoked indirectly by the EXIT trap below.
# shellcheck disable=SC2317
cleanup() {
    local status=$?
    trap - EXIT
    printf '{"display":%s,"ownedXvfbPid":%s,"exit":%s,"startedAt":"%s","readyAt":"%s","completedAt":"%s","ready":%s,"connectionAttempts":%s,"readinessDeadlineSeconds":30,"stage":"%s","inputRequested":"synthetic ImGui events","renderingRequested":"SDL X11 window; software renderer","nativeDialogs":"injected, not OS-dialog qualification"}\n' \
        "$display_number" "${display_pid:-null}" "$status" "$started" "$ready_at" "$(date -u +%FT%TZ)" "$ready" "$probe_attempts" "$stage" >"$evidence/session.json"
    if [[ -n $display_pid ]] && kill -0 "$display_pid" 2>/dev/null; then
        kill -TERM "$display_pid" || : # It may have exited after the probe.
        for ((shutdown=0;shutdown<50;shutdown++)); do
            kill -0 "$display_pid" 2>/dev/null || break
            sleep .1
        done
        if kill -0 "$display_pid" 2>/dev/null; then kill -KILL "$display_pid" || :; fi
        wait "$display_pid" || : # Expected termination of this script's server.
    fi
    exit "$status"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
# Dedicated synthetic-data display, Unix socket only; no existing user's
# display/session is accessed. -displayfd selects an available owned display.
Xvfb -displayfd 3 -screen 0 1600x1400x24 -nolisten tcp -ac \
    3>"$evidence/display" >"$evidence/xvfb.log" 2>&1 &
display_pid=$!
deadline=$((SECONDS+30))
while ((SECONDS<deadline)); do
    if ! kill -0 "$display_pid" 2>/dev/null; then
        printf '%s\n' 'Owned Xvfb exited before readiness.' >&2
        exit 2
    fi
    # displayfd publication and a live PID alone do not prove a client can
    # connect. Probe the actual SDL X11 window/renderer on this owned display.
    if read -r candidate < "$evidence/display" && [[ $candidate =~ ^[0-9]+$ ]]; then
        display_number=$candidate
        ((probe_attempts+=1))
        if DISPLAY=":$display_number" SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software \
            timeout --signal=TERM --kill-after=1 2 "$binary" --probe-display "$evidence/probe-$probe_attempts.json" \
            >"$evidence/probe-$probe_attempts.log" 2>&1; then
            ready=true;ready_at=$(date -u +%FT%TZ);break
        fi
    fi
    sleep .25
done
if [[ $ready != true ]] || ! kill -0 "$display_pid" 2>/dev/null; then
    printf '%s\n' 'Owned Xvfb did not accept an SDL X11 client within the 30-second readiness deadline.' >&2
    exit 2
fi
stage=application
if [[ $# == 3 ]]; then
    # Exercise the shipped GUI entrypoint separately, with no picker/Start
    # interaction and no model. The injected rendering journeys run afterward.
    smoke_status=0
    DISPLAY=":$display_number" SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software XDG_DATA_HOME="$evidence/shipped-data" \
        timeout --signal=TERM --kill-after=2 3 "$3" >"$evidence/shipped-gui.log" 2>&1 || smoke_status=$?
    printf '{"exit":%s,"expectedTimeout":124,"seconds":3,"coverage":"Shipped GUI stayed live on owned X11 display; no job started"}\n' "$smoke_status" > "$evidence/shipped-gui.json"
    if [[ $smoke_status != 124 ]]; then
        printf 'Shipped GUI failed its bounded idle launch: %s\n' "$smoke_status" >&2
        exit 1
    fi
fi
status=0
DISPLAY=":$display_number" SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software XDG_DATA_HOME="$evidence/data" \
    timeout --signal=TERM --kill-after=5 180 "$binary" "$evidence/journeys" --native-session \
    >"$evidence/application.log" 2>&1 || status=$?
stage=completed
exit "$status"
