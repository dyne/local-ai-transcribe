#!/usr/bin/env bash
set -Eeuo pipefail
if [[ ${1-} == --help ]]; then
    printf '%s\n' 'Usage: RunDesktopSession.sh ABS_TEST_BINARY NEW_EVIDENCE_DIRECTORY [--ci-timeout-seconds 180..900]'
    exit 0
fi
if [[ ( $# != 2 && $# != 4 ) || ! -x $1 || -e $2 ]]; then
    printf '%s\n' 'Supply an executable application-test and a new evidence directory.' >&2
    exit 2
fi
session_timeout=180
timeout_source=default
if [[ $# == 4 ]]; then
    if [[ $3 != --ci-timeout-seconds || ! $4 =~ ^[1-9][0-9]{2}$ || $4 -lt 180 || $4 -gt 900 || ( ${CI:-} != true && ${CI:-} != 1 ) ]]; then
        printf '%s\n' 'The explicit CI-only session timeout requires CI=true and 180..900 seconds.' >&2
        exit 2
    fi
    session_timeout=$4
    timeout_source=ci-override
fi
timeout_program=timeout
if command -v gtimeout >/dev/null; then timeout_program=gtimeout; fi
for required in Xvfb "$timeout_program"; do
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
    printf '{"display":%s,"ownedXvfbPid":%s,"exit":%s,"startedAt":"%s","readyAt":"%s","completedAt":"%s","ready":%s,"connectionAttempts":%s,"readinessDeadlineSeconds":30,"timeoutSeconds":%s,"timeoutSource":"%s","stage":"%s","inputRequested":"synthetic ImGui events","renderingRequested":"SDL X11 window; software renderer","nativeDialogs":"injected, not OS-dialog qualification"}\n' \
        "$display_number" "${display_pid:-null}" "$status" "$started" "$ready_at" "$(date -u +%FT%TZ)" "$ready" "$probe_attempts" "$session_timeout" "$timeout_source" "$stage" >"$evidence/session.json"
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
            "$timeout_program" --signal=TERM --kill-after=1 2 "$binary" --probe-display "$evidence/probe-$probe_attempts.json" \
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
status=0
DISPLAY=":$display_number" SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software XDG_DATA_HOME="$evidence/data" \
    "$timeout_program" --signal=TERM --kill-after=5 "$session_timeout" "$binary" "$evidence/journeys" --native-session \
    >"$evidence/application.log" 2>&1 || status=$?
stage=completed
exit "$status"
