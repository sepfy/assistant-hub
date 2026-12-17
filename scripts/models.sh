#!/usr/bin/env bash
set -euo pipefail
root="${AKIT_MODELS:-$HOME/.cache/akit}"
mkdir -p "$root/sensevoice" "$root/tts"
cd "$root"
stt=sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17
tts=vits-melo-tts-zh_en
base=https://github.com/k2-fsa/sherpa-onnx/releases/download
if [[ ! -s sensevoice/model.int8.onnx || ! -s sensevoice/tokens.txt ]]; then
 curl -fsSL "$base/asr-models/$stt.tar.bz2" |
 tar xj -C sensevoice --strip-components=1 "$stt/model.int8.onnx" "$stt/tokens.txt"
fi
if [[ ! -s tts/$tts/model.onnx || ! -s tts/$tts/lexicon.txt ]]; then
 curl -fsSL "$base/tts-models/$tts.tar.bz2" | tar xj -C tts
fi
sha256sum --check - <<'SUM'
c71f0ce00bec95b07744e116345e33d8cbbe08cef896382cf907bf4b51a2cd51  sensevoice/model.int8.onnx
f449eb28dc567533d7fa59be34e2abca8784f771850c78a47fb731a31429a1dc  sensevoice/tokens.txt
bf30582eb1b012250a35b1a4a80e7dfbcf8485e7bb9de0d95efbbeef0e4ad86d  tts/vits-melo-tts-zh_en/model.onnx
SUM
