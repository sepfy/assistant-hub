#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
d=$(mktemp -d)
trap 'if [[ -n ${pid:-} ]]; then kill "$pid" 2>/dev/null || :; fi; unlink "$d/opencode"; unlink "$d/log"; rmdir "$d"' EXIT
install -m755 tests/acp-agent.mjs "$d/opencode"
coproc ACP { exec env OPENAI_API_KEY=test ASSISTANT_HUB_PORT=41812 ASSISTANT_HUB_ACP=opencode PATH="$d:$PATH" "${1:-./build/assistant-hub}" > "$d/log" 2>&1; }
pid=$ACP_PID
until_log(){
 for n in {1..160}; do if grep -qF "$1" "$d/log" 2>/dev/null;then return; fi;sleep 0.1;done
 cat "$d/log";exit 1
}
until_log "Assistant Hub ready"
echo '/task hello' >&"${ACP[1]}"
until_log 'response hello'
echo '/task 你好' >&"${ACP[1]}"
until_log 'response 你好'
echo '/task permission' >&"${ACP[1]}"
until_log '背景代理回覆：cancelled'
echo '/task wait' >&"${ACP[1]}"
until_log 'waiting for cancel'
sleep .2
echo '/status' >&"${ACP[1]}"
until_log '計畫共2步，已完成1步。已完成1次工具呼叫，共1次。'
echo '/task second' >&"${ACP[1]}"
until_log '已有背景工作'
echo '/cancel' >&"${ACP[1]}"
until_log '背景工作已取消'
echo '/task next' >&"${ACP[1]}"
until_log 'response next'
if grep -Eq 'ignore|private' "$d/log"; then exit 1;fi
echo 'ACP passed'
