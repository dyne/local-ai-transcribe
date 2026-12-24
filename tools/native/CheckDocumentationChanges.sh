#!/usr/bin/env bash
# GitHub checks out a synthetic merge commit for pull_request workflows.
set -euo pipefail

changes=$(mktemp)
trap 'rm -f -- "$changes"' EXIT

if ! git rev-parse --verify -q 'HEAD^2' >/dev/null; then
    echo 'docs_only=false'
    exit 0
fi
git diff --name-only --no-renames -z HEAD^1 HEAD -- > "$changes"
if [[ ! -s "$changes" ]]; then
    echo 'docs_only=false'
    exit 0
fi
while IFS= read -r -d '' path; do
    case "$path" in
        GUIDE.md|HARDWARE-TESTING.md|tests/reference/*.md) ;;
        *)
            echo 'docs_only=false'
            exit 0
            ;;
    esac
done < "$changes"

# This is the required check for an allowlisted documentation-only change.
git diff --check HEAD^1 HEAD -- >&2
echo 'docs_only=true'
