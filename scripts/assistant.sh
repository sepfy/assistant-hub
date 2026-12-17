#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
mkdir -p "$HOME/.local/state/assistant-hub/research/work"
export ASSISTANT_HUB_ACP=research
exec ./build/assistant-hub
