#!/usr/bin/env bash
set -Eeuo pipefail
if [[ ${1-} == --help ]]; then
    printf '%s\n' 'Usage: RunDesktopSession.sh ABS_TEST_BINARY NEW_EVIDENCE_DIRECTORY'
    exit 0
fi
if [[ $# != 2 || ! -x $1 || -e $2 ]]; then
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
# Invoked indirectly by the EXIT trap below.
# shellcheck disable=SC2317
cleanup() {
    local status=$?
    trap - EXIT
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
for ((attempt=0;attempt<100;attempt++)); do
    [[ -s $evidence/display ]] && break
    if ! kill -0 "$display_pid" 2>/dev/null; then
        printf '%s\n' 'Owned Xvfb exited before readiness.' >&2
        exit 2
    fi
    sleep .05
done
if [[ ! -s $evidence/display ]]; then
    printf '%s\n' 'Owned Xvfb did not become ready within five seconds.' >&2
    exit 2
fi
read -r display_number < "$evidence/display"
if [[ ! $display_number =~ ^[0-9]+$ ]]; then
    printf '%s\n' 'Owned Xvfb did not report a display number.' >&2
    exit 2
fi
started=$(date -u +%FT%TZ)
status=0
DISPLAY=":$display_number" SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software XDG_DATA_HOME="$evidence/data" \
    timeout --signal=TERM --kill-after=5 180 "$binary" "$evidence/journeys" \
    >"$evidence/application.log" 2>&1 || status=$?
printf '{"display":%s,"ownedXvfbPid":%s,"exit":%s,"startedAt":"%s","completedAt":"%s","input":"synthetic ImGui events","rendering":"actual SDL X11 window; software renderer","nativeDialogs":"injected, not OS-dialog qualification"}\n' \
    "$display_number" "$display_pid" "$status" "$started" "$(date -u +%FT%TZ)" >"$evidence/session.json"
exit "$status"
