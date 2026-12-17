# Assistant Hub

Assistant Hub is a single-user C++ voice assistant for Linux x86-64. The browser sends audio over WebRTC. The local process detects speech, transcribes it, and synthesizes replies. General conversation uses the OpenAI Responses API. Optional background research runs through OpenCode.

## Build and test

Tested on Ubuntu 24.04 x86-64. Use a C++20 toolchain with `std::format` support, such as GCC 13, plus CMake 3.20 or newer, Make, curl, unzip, tar, bzip2, apt, OpenSSL 3, `libcurl.so.4`, and `libopus.so.0`. The build script downloads development files into `.deps/`. Models default to `~/.cache/assistant-hub`. Keep both caches out of version control.

Run these commands from the repository root. The model download script and catalog test use the Python 3 standard library. The server itself does not require Python or Node.js. The mock ACP test requires Node.js.

```bash
./scripts/models.sh
./scripts/build.sh
ctest --test-dir build --output-on-failure
```

The tests exercise Chinese and English speech, streamed text, memory retrieval, and a mock agent. The speech test synthesizes two fixed phrases and transcribes them locally. It needs neither a microphone nor an API key. Run it separately with `./build/assistant-hub --self-test`.

You can launch the binary from another directory. Rebuild after moving the checkout because the binary uses build-time paths for libraries, the STT catalog, Silero VAD, the web client, language resources, and speech test fixtures.

## Start a session

The server checks `VOICE_LLM_KEY_FILE`, then `OPENAI_API_KEY`, then `~/Documents/oai`. Keep the key outside the repository. For example, if you have saved it in a private file, run

```bash
export VOICE_LLM_KEY_FILE="$HOME/.config/assistant-hub/oai"
./build/assistant-hub
```

Open [the web client](http://127.0.0.1:41792), click the power button, and allow microphone access. Press Ctrl+C in the terminal to stop the server. The server listens only on IPv4 loopback. Use a trusted machine. The `/test/status` response includes connection credentials and conversation text, so avoid sharing the full response.

With `ASSISTANT_HUB_ACP` unset, the binary runs in chat mode. For public research, install OpenCode and start the following script instead.

```bash
./scripts/assistant.sh
```

## Audio and streaming

The browser streams Opus packets over WebRTC. Silero VAD detects continuous speech and waits for a pause. The recognizer then processes the completed segment. Neither configured backend produces partial transcripts while you speak.

The assistant streams text from the language model and sends complete phrases to MeloTTS. Playback can overlap synthesis of the next phrase. Each phrase must finish synthesis before its own playback begins.

| Setting | Default | Purpose |
| --- | --- | --- |
| `ASSISTANT_HUB_PORT` | `41792` | Local web client port |
| `ASSISTANT_HUB_MODELS` | `~/.cache/assistant-hub` | Model directory |
| `ASSISTANT_HUB_STT` | `paraformer` | Speech recognizer |
| `ASSISTANT_HUB_PARTIAL_MS` | `300` | Preview interval in milliseconds (100–5000). Set to 0 for final recognition only. |
| `ASSISTANT_HUB_SILENCE_MS` | `230` | Silence before ending a speech segment, clamped to 100–1000 ms |
| `VOICE_LLM_MODEL` | `gpt-5.4-mini` | Foreground conversation model |

### Switch speech recognition models

Run `./build/assistant-hub --list-stt` to list registered model IDs, including models you have yet to download. The default is Paraformer Mandarin INT8 (`sherpa-onnx-paraformer-zh-2023-09-14`), which usually returns Simplified Chinese without punctuation. For multilingual speech, try SenseVoice. The two models have separate caches. Use the same setting during download and launch, and restart the process after switching. Check `sttBackend` in `/test/status` to confirm which model loaded.

```bash
export ASSISTANT_HUB_STT=sensevoice
./scripts/models.sh
./build/assistant-hub --self-test
./build/assistant-hub
```

Use `unset ASSISTANT_HUB_STT` to restore Paraformer for the next launch. The server loads one model at startup. Both backends run locally on CPU.

### Partial and final recognition

The chat panel shows a temporary transcript while you speak. One CPU worker decodes the accumulated audio every 300 ms after speech detection. It keeps only the latest pending preview and prioritizes final segments. Periodic previews stop after 18 seconds of audio to bound the work per decode. This uses repeated offline inference and consumes more CPU than final-only recognition.

With a silence threshold of at least 200 ms, a second detector tries a candidate 128 ms before the normal endpoint. Only the normal detector ends the utterance. A nonempty cached result is reused only for identical audio in the same utterance and session. If speech resumes or the audio differs, the full final segment is decoded as needed.

`/test/status` exposes the current draft in `partial`. Only the final `recognized` event enters the conversation and assistant queue. The `stt_reused` event marks a cache hit. `stt_final_ms` measures the remaining wait after the normal endpoint, excluding earlier CPU work. Set `ASSISTANT_HUB_PARTIAL_MS=0` to disable both previews and the early detector.

### Add a speech recognition model

The downloader and server read [models/stt.json](models/stt.json). For a compatible sherpa-onnx checkpoint, copy an existing JSON object under a new model ID. IDs accept letters, digits, underscores, and hyphens. Each ID names a separate cache directory.

| Field | Value |
|---|---|
| `architecture` | `paraformer` or `sensevoice` |
| `archive` | sherpa-onnx ASR release archive name without `.tar.bz2` |
| `model_file` | ONNX filename alongside `tokens.txt` inside the archive |
| `model_sha256` | SHA-256 of the extracted ONNX file |
| `tokens_sha256` | SHA-256 of the extracted `tokens.txt` |

Use the new ID in the commands above. No rebuild is needed for a compatible checkpoint. Use a fresh ID when changing weights so the old cache stays available.

For another sherpa-onnx offline architecture, extend the configuration in [src/stt.cpp](src/stt.cpp). For a different inference engine, implement [`stt::Recognizer`](src/stt.hpp) and select it in `stt::load`. The input is a complete utterance of mono 16 kHz float samples. Return a UTF-8 transcript or an empty string for silence. Engines with different asset layouts also need download support in `scripts/models.sh`.

The local time, task status, result, and cancellation shortcuts recognize the Mandarin phrases in [the language catalog](locales/zh-TW.json). The catalog also contains prompts, spoken status messages, and memory search exclusions. Restart the process after editing it. The English speech test checks recognition only.

### Measure latency

Ask for the current time in Mandarin to exercise the local path. To try a shorter pause, run `ASSISTANT_HUB_SILENCE_MS=180 ./build/assistant-hub`. Shorter pauses can split a sentence too early.

The terminal and `/test/status` report milliseconds. The `stop_to_first_rtp_ms` timer starts when VAD delivers a segment and ends at the first outbound audio packet. It includes recognition, response generation, and synthesis. It excludes the silence threshold, browser jitter buffer, and speaker playback. The `llm_first_text_ms` and `first_phrase_ms` timers share a start time. Do not add them together. Local shortcuts emit the same timing events even when no model request is sent.

### Browser playback test

Use a separate idle chat process with ACP disabled, Google Chrome, and Node.js 22 or newer. Prepare a mono WAV with one synthetic utterance and at least three seconds of silence at each end. Match the test port to the server port.

```bash
ASSISTANT_HUB_PORT=41823 ./build/assistant-hub
# In another terminal
ASSISTANT_HUB_PORT=41823 node tests/browser.mjs /path/to/mic.wav 1
```

The final argument is the expected number of completed replies. Headless Chrome uses the WAV as its microphone. The test checks received WebRTC packets, audio energy, and timing. General requests can incur OpenAI charges. The standard CTest suite makes no OpenAI calls.

## Background research

Ask the assistant to research a topic and cite sources. The foreground model can call `delegate_research` and show the topic in the transcript. You can keep talking while one job runs. Disconnecting the browser leaves the job running.

- Ask for progress to invoke `task_status`. Progress uses the agent's plan, tool events, and elapsed time. A completed tool call does not mean the whole job has finished. The assistant checks whether to announce progress every 25 seconds and skips announcements while listening or speaking.
- The transcript shows the answer and any sources the agent provides. The assistant reads a summary when idle. Use `task_result` to repeat the latest result from this process.
- Use the voice cancellation shortcut or type `/cancel` in the terminal to request cancellation.

The research agent uses separate OpenCode settings and a working directory under `~/.local/state/assistant-hub/research`. It allows only `websearch`, `webfetch`, and `todowrite` and skips personal MCP settings. These permissions do not provide OS-level isolation. Research prompts may reach OpenCode, OpenAI, and search providers and can incur charges. Keep private data and credentials out of research prompts.

## Memory

Chat and research on the default port retain up to 1,000 turns or research summaries in `~/.local/state/assistant-hub/history.json`. This plaintext file uses mode `0600`. Memory survives restarts, but the browser does not reload earlier transcripts. Requests use `store: false` and include the latest six turns plus up to two older keyword matches. Search uses text matching, so synonyms and different Chinese writing systems can affect recall.

Other ports and project mode use short-term memory by default. Set `ASSISTANT_HUB_MEMORY_FILE` to a path used by only one process, or set it to `off` to disable disk storage. To reset memory, stop the process and move the history file to a backup location. OpenCode maintains its own sessions and logs separately.

## Optional project mode

Install and authenticate `opencode`, `codex-acp`, or `claude-agent-acp`. Run the binary from the target project directory, substituting the actual binary path and choosing `opencode`, `codex`, or `claude` for `ASSISTANT_HUB_ACP`.

```bash
ASSISTANT_HUB_ACP=opencode /path/to/assistant-hub/build/assistant-hub
```

Microphone input can initiate project operations with the external agent's permissions. The terminal accepts `/task <instruction>`, `/status`, and `/cancel`. Only an interactive terminal can approve a request with `/allow <six-digit-code>`. The assistant rejects requests on `/deny`, after 60 seconds, or without an interactive terminal. Check active work before stopping the process.

## Source layout

| Path | Responsibility |
| --- | --- |
| `src/main.cpp` | HTTP routes, status, and speech self-test |
| `src/media.cpp` | WebRTC and Opus transport |
| `src/voice.cpp` | Silero VAD, speech queues, and MeloTTS |
| `src/stt.hpp`, `src/stt.cpp` | Recognition interface, model selection, and sherpa-onnx offline inference |
| `models/stt.json` | Speech recognition models and file checksums |
| `src/agent.cpp`, `src/stream.hpp` | Responses API, server-sent events, and phrase boundaries |
| `src/acp.cpp` | Agent subprocesses and ACP v1 over standard input and output |
| `src/memory.cpp` | Local conversation history and keyword retrieval |
| `src/messages.hpp`, `locales/` | Shared language resources |
| `test-client/index.html` | WebRTC browser client |

This development build supports browser WebRTC with Opus. The Pico HTTPS gateway is not integrated.
