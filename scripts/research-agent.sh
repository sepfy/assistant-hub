#!/usr/bin/env bash
# Independent OpenCode configuration for read-only public research.
set -euo pipefail
umask 077
base="$HOME/.local/state/assistant-hub/research"
mkdir -p "$base"/{config,data,work,state}
export XDG_CONFIG_HOME="$base/config" XDG_DATA_HOME="$base/data" XDG_STATE_HOME="$base/state"
cd "$base/work"
if [[ -n ${VOICE_LLM_KEY_FILE:-} ]]; then
  OPENAI_API_KEY=$(<"$VOICE_LLM_KEY_FILE")
elif [[ -z ${OPENAI_API_KEY:-} ]]; then
  OPENAI_API_KEY=$(<"$HOME/Documents/oai")
fi
export OPENAI_API_KEY OPENCODE_ENABLE_EXA=1
unset OPENCODE_CONFIG OPENCODE_CONFIG_DIR
export OPENCODE_CONFIG_CONTENT='{"permission":{"*":"deny","websearch":"allow","webfetch":"allow","todowrite":"allow"},"model":"openai/gpt-5.4-mini"}'
exec opencode acp --pure
