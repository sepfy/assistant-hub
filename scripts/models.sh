#!/usr/bin/env bash
set -euo pipefail
root="${ASSISTANT_HUB_MODELS:-$HOME/.cache/assistant-hub}"
backend="${ASSISTANT_HUB_STT:-paraformer}"
manifest="$(dirname "$0")/../models/stt.json"
fields=$(python3 - "$manifest" "$backend" <<'PYTHON'
import json
import re
import sys

def unique_keys(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            sys.exit(f"Duplicate STT key: {key}")
        result[key] = value
    return result

path, backend = sys.argv[1:]
with open(path, encoding="utf-8") as source:
    catalog = json.load(source, object_pairs_hook=unique_keys)
if not isinstance(catalog, dict) or not catalog:
    sys.exit(f"Invalid STT catalog: {path}")
for name, entry in catalog.items():
    if not re.fullmatch(r"[a-zA-Z0-9_-]+", name) or not isinstance(entry, dict):
        sys.exit(f"Invalid STT entry: {name}")
    for key in ("architecture", "archive", "model_file", "model_sha256", "tokens_sha256"):
        pattern = r"[a-f0-9]{64}" if key.endswith("_sha256") else r"[a-zA-Z0-9_-][a-zA-Z0-9_.-]*"
        if not isinstance(entry.get(key), str) or not re.fullmatch(pattern, entry[key]):
            sys.exit(f"Invalid {key} for STT model {name}")
if backend not in catalog:
    sys.exit(f"Unknown ASSISTANT_HUB_STT={backend}. Available: {', '.join(catalog)}")
entry = catalog[backend]
print(entry["archive"], entry["model_file"], entry["model_sha256"], entry["tokens_sha256"])
PYTHON
)
read -r stt model model_sha tokens_sha <<< "$fields"
mkdir -p "$root/$backend" "$root/tts"
cd "$root"
tts=vits-melo-tts-zh_en
base=https://github.com/k2-fsa/sherpa-onnx/releases/download
if [[ ! -s "$backend/$model" || ! -s "$backend/tokens.txt" ]]; then
  tmp=$(mktemp -d .stt.XXXXXX)
  trap 'rm -rf "$tmp"' EXIT
  curl -fsSL --retry 2 "$base/asr-models/$stt.tar.bz2" |
    tar xj -C "$tmp" --strip-components=1 "$stt/$model" "$stt/tokens.txt"
  printf '%s  %s\n' "$model_sha" "$tmp/$model" "$tokens_sha" "$tmp/tokens.txt" | sha256sum -c -
  mv "$tmp/$model" "$tmp/tokens.txt" "$backend/"
fi
if [[ ! -s tts/$tts/model.onnx || ! -s tts/$tts/lexicon.txt ]]; then
 curl -fsSL "$base/tts-models/$tts.tar.bz2" | tar xj -C tts
fi
sha256sum --check - <<SUM
$model_sha  $backend/$model
$tokens_sha  $backend/tokens.txt
bf30582eb1b012250a35b1a4a80e7dfbcf8485e7bb9de0d95efbbeef0e4ad86d  tts/vits-melo-tts-zh_en/model.onnx
SUM
