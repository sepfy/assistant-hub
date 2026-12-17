#!/usr/bin/env bash
set -euo pipefail
root="${AKIT_MODELS:-$HOME/.cache/akit}"
backend="${AKIT_STT:-paraformer}"
case "$backend" in
  paraformer)
    stt=sherpa-onnx-paraformer-zh-2023-09-14
    model_sha=f36a0433bcf096bd6d6f11b80a3ac8bed110bdca632fe0d731df8d1a84475945
    tokens_sha=59aba8873a2ed1e122c25fee421e25f283b63290efbde85c1f01a853d83cb6e6
    ;;
  sensevoice)
    stt=sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17
    model_sha=c71f0ce00bec95b07744e116345e33d8cbbe08cef896382cf907bf4b51a2cd51
    tokens_sha=f449eb28dc567533d7fa59be34e2abca8784f771850c78a47fb731a31429a1dc
    ;;
  *) echo 'AKIT_STT must be paraformer or sensevoice' >&2; exit 1 ;;
esac
mkdir -p "$root/$backend" "$root/tts"
cd "$root"
tts=vits-melo-tts-zh_en
base=https://github.com/k2-fsa/sherpa-onnx/releases/download
if [[ ! -s "$backend/model.int8.onnx" || ! -s "$backend/tokens.txt" ]]; then
  tmp=$(mktemp -d .stt.XXXXXX)
  trap 'rm -rf "$tmp"' EXIT
  curl -fsSL --retry 2 "$base/asr-models/$stt.tar.bz2" |
    tar xj -C "$tmp" --strip-components=1 "$stt/model.int8.onnx" "$stt/tokens.txt"
  printf '%s  %s\n' "$model_sha" "$tmp/model.int8.onnx" "$tokens_sha" "$tmp/tokens.txt" | sha256sum -c -
  mv "$tmp/model.int8.onnx" "$tmp/tokens.txt" "$backend/"
fi
if [[ ! -s tts/$tts/model.onnx || ! -s tts/$tts/lexicon.txt ]]; then
 curl -fsSL "$base/tts-models/$tts.tar.bz2" | tar xj -C tts
fi
sha256sum --check - <<SUM
$model_sha  $backend/model.int8.onnx
$tokens_sha  $backend/tokens.txt
bf30582eb1b012250a35b1a4a80e7dfbcf8485e7bb9de0d95efbbeef0e4ad86d  tts/vits-melo-tts-zh_en/model.onnx
SUM
