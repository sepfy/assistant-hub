#!/usr/bin/env bash
set -euo pipefail
binary=$1
project=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export ASSISTANT_HUB_MODELS="$tmp"

"$binary" --list-stt > "$tmp/models"
python3 -c 'import json, sys; print(*sorted(json.load(sys.stdin)), sep="\n")' \
  < "$project/models/stt.json" > "$tmp/expected"
diff -u "$tmp/expected" "$tmp/models"

expect_error() {
  local message=$1
  shift
  if "$@" > "$tmp/log" 2>&1 || ! grep -Fq "$message" "$tmp/log"; then
    cat "$tmp/log" >&2
    exit 1
  fi
}

unset ASSISTANT_HUB_STT
expect_error "ASSISTANT_HUB_STT=paraformer ./scripts/models.sh" "$binary" --self-test
export ASSISTANT_HUB_STT=sensevoice
expect_error "ASSISTANT_HUB_STT=sensevoice ./scripts/models.sh" "$binary" --self-test
export ASSISTANT_HUB_STT=unknown-model
expect_error "Unknown ASSISTANT_HUB_STT=unknown-model" "$binary" --self-test
expect_error "Unknown ASSISTANT_HUB_STT=unknown-model" "$project/scripts/models.sh"
