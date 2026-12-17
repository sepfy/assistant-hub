#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
mkdir -p "$HOME/.local/state/akit/research/work"
export AKIT_ACP=research
exec ./build/akit
