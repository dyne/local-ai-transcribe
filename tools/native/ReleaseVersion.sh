#!/usr/bin/env bash
set -euo pipefail

stable='^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$'
emit() {
    printf '%s=%s\n' "$1" "$2"
    if [[ -n ${GITHUB_OUTPUT:-} ]]; then
        printf '%s=%s\n' "$1" "$2" >> "$GITHUB_OUTPUT"
    fi
}
fail() { printf '%s\n' "$*" >&2; exit 1; }

case ${1:-} in
    prepare)
        [[ $# == 2 && $2 =~ ^[0-9a-f]{40}$ ]] || fail 'prepare requires the exact checkout SHA'
        [[ $(git rev-parse HEAD) == "$2" ]] || fail 'Checkout differs from the event SHA'
        tags=$(git tag --merged "$2" --sort=-version:refname)
        baseline=''
        while IFS= read -r tag; do
            if [[ $tag =~ $stable ]]; then baseline=$tag; break; fi
        done <<< "$tags"
        [[ -n $baseline ]] || fail 'No reachable stable application tag'
        exact=$(git tag --points-at "$2")
        retry=''
        while IFS= read -r tag; do
            if [[ $tag =~ $stable ]]; then
                [[ -z $retry ]] || fail 'Multiple stable tags point at this checkout'
                [[ $(git cat-file -t "refs/tags/$tag") == commit ]] || fail 'Release retry requires a lightweight tag'
                retry=$tag
            fi
        done <<< "$exact"
        [[ -z $retry || $retry == "$baseline" ]] || fail 'Retry tag is not the highest reachable stable version'
        emit baseline "$baseline"
        emit retry "$retry"
        ;;
    resolve)
        [[ $# == 6 ]] || fail 'resolve requires baseline, retry, current, next and bump'
        baseline=$2 retry=$3 current=$4 next=$5 bump=$6
        [[ $baseline =~ $stable ]] || fail 'Invalid baseline version'
        if [[ -n $retry ]]; then
            [[ $retry == "$baseline" ]] || fail 'Retry version differs from baseline'
            emit version "$retry"
            emit release true
            exit 0
        fi
        [[ $current == "$baseline" ]] || fail 'Semver action current version differs from the selected baseline'
        if [[ $baseline == v2.2.0 ]]; then
            [[ $bump == major && $next == v3.0.0 ]] || fail 'Native cutover requires BREAKING CHANGE: major v2.2.0 -> v3.0.0'
        elif [[ -z $bump || $bump == none ]]; then
            [[ -z $next || $next == "$current" ]] || fail 'Unexpected next version without a bump'
            emit version ''
            emit release false
            exit 0
        fi
        [[ $next =~ $stable ]] || fail 'Invalid next version'
        IFS=. read -r major minor patch <<< "${current#v}"
        case $bump in
            major) expected="v$((major + 1)).0.0" ;;
            minor) expected="v$major.$((minor + 1)).0" ;;
            patch) expected="v$major.$minor.$((patch + 1))" ;;
            *) fail 'Unknown semver bump' ;;
        esac
        [[ $next == "$expected" ]] || fail 'Next version does not match its conventional bump'
        emit version "$next"
        emit release true
        ;;
    *) fail 'Use prepare or resolve' ;;
esac
