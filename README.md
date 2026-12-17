# AKIT C++ 語音測試版

Linux x86-64 的單一使用者語音助手。啟動後打開 [原版 Web 測試頁](http://127.0.0.1:41792)，點電源，允許麥克風。只監聽本機 IPv4。Ctrl+C 結束程序。

```bash
cd ~/Workspace/akit-cpp
./scripts/assistant.sh
```

金鑰依序讀取 `VOICE_LLM_KEY_FILE`、`OPENAI_API_KEY`、`~/Documents/oai`。原始音訊在本機處理。這是單人服務，測試頁和狀態資料只適合信任的主機。

## 研究助手

`./scripts/assistant.sh` 啟動公開研究模式，需已安裝 opencode。直接執行 `./build/akit` 在未設定 AKIT_ACP 時只聊天。網頁外觀與原版相同。

- 說「幫我上網查一下適合一般電腦的中文語音模型，附上來源」讓前景模型呼叫 `delegate_research`。對話欄會顯示派發的題目。一次只執行一項工作，期間仍能聊天。
- 說「工作進度」或「進度如何」直接查狀態。其他問法可由模型呼叫 `task_status`。進度取自 ACP 的工具、計畫與時間，工具結束不代表整個工作完成。每 25 秒檢查是否適合主動播報，收音或播音中會略過。
- 完成後對話欄顯示文字與代理提供的來源，閒置時播報摘要。「工作結果」或 `task_result` 可重聽本次程序最近的結果。中斷連線不會停止工作。「取消工作」或終端機 `/cancel` 會送出取消要求。
- 公開研究使用獨立的 OpenCode 設定與工作目錄，僅允許 websearch、webfetch 與 todowrite。這是工具權限設定，沒有作業系統層級的沙箱。勿把私密資料或憑證放入研究題目。研究問題會交給 OpenCode、OpenAI 與網路搜尋服務，可能產生額外費用。OpenCode 自己的會話與日誌位於 `~/.local/state/akit/research`。研究模式不載入個人 MCP 設定。普通專案操作另見下方 ACP 章節。

## 對話記憶

預設 41792 的聊天及研究模式用 `~/.local/state/akit/history.json` 保留最近 1000 筆對話或研究摘要。使用者檔案權限 0600，內容為明文。重啟會保留記憶，但不會將舊紀錄重新顯示在網頁。送往前景 OpenAI Responses API 的文字包含最近六輪和最多兩輪按關鍵字比對的舊對話，使用 `store:false`。未做語意向量搜尋，繁簡用字或同義詞可能影響查找。

其他連接埠及專案模式預設只用短期記憶。可指定 `AKIT_MEMORY_FILE` 覆寫，請使用單一程序獨享的檔案。設為 `off` 可停用對話記憶落盤。若想重新開始，先停止服務，再將 history.json 移至備份位置。這不會清除 OpenCode 的獨立資料。

## 編譯與驗證

已在 Ubuntu 24.04 x86-64 測試。需要 C++20、CMake、make、curl、unzip、tar、bzip2、apt、OpenSSL 3、libcurl.so.4 與 libopus.so.0。相依的開發檔下載並解開到本機 .deps，勿把這個資料夾提交。模型預設沿用 ~/.cache/akit。主程式沒有 Node 或 Python 依賴，模擬 ACP 測試使用 Node。

```bash
./scripts/models.sh
./scripts/build.sh
ctest --test-dir build --output-on-failure
```

從其他目錄啟動也可使用。執行檔目前使用建置時的專案絕對路徑尋找 Web 測試頁、Silero 與共享函式庫。移動目錄後請重新建置。這是開發版本，尚未封裝成可攜式安裝包。

## 本機語音辨識

預設使用 Paraformer 中文版 INT8（sherpa-onnx-paraformer-zh-2023-09-14），適合以中文為主的對話。輸出通常是簡體中文且沒有標點。需要多語辨識時可以切回原版 SenseVoice。兩個模型分開快取，切換後要重新啟動服務。下載和執行時請使用相同的 `AKIT_STT` 值。

```bash
export AKIT_STT=sensevoice  # 或 paraformer
./scripts/models.sh
./build/akit --self-test
./scripts/assistant.sh
```

`--self-test` 在本機合成並辨識「現在幾點」，不使用麥克風或雲端服務。服務運行時可從 `/test/status` 的 `sttBackend` 核對載入的模型。此端點也會回傳連線憑證與對話，請勿公開完整內容。

## 如何測延遲

`AKIT_PORT` 預設 41792，`VOICE_LLM_MODEL` 預設 gpt-5.4-mini。用 `AKIT_SILENCE_MS=180 ./build/akit` 可縮短預設的 230 ms 靜音判定，句中停頓可能被誤切。說「現在幾點」可測本地路徑。一般對話採用串流文字，遇到完整短語即合成，不用等整個回答，下一段可與播放重疊。MeloTTS 每段合成完成才會播放。

終端機及 /test/status 的事件使用毫秒。stop_to_first_rtp_ms 是 VAD 交出語段後到送出第一包 RTP 的時間，含辨識、等待模型及合成，不含靜音判定、瀏覽器抖動緩衝或喇叭。llm_first_text_ms 和 first_phrase_ms 同起點，不能相加。純本機指令沿用同一套文字輸出計時，此時沒有呼叫 LLM。

## 選用 ACP

一般啟動不開啟專案操作。要測背景工作，可從目標專案目錄執行以下指令。opencode 可替換為 codex 或 claude，需先安裝並登入 opencode、codex-acp 或 claude-agent-acp。

```bash
AKIT_ACP=opencode ~/Workspace/akit-cpp/build/akit
```

啟用後，麥克風可觸發專案操作。外部代理沿用自己的存取權限。一次一項工作，可說「工作進度」或「取消工作」，亦可在終端輸入 `/task 指令`、`/status`、`/cancel`。授權只接受互動終端的 `/allow 六位代碼`，`/deny`、逾時 60 秒或無互動終端均拒絕。結束前請先確認背景工作狀態。此版限瀏覽器 WebRTC Opus，尚未接入 Pico HTTPS 閘道。

## 原始碼

- src/main.cpp 管理 HTTP 路由和測試頁狀態。
- src/media.cpp 使用 libdatachannel、libopus 收發音訊。
- src/voice.cpp 使用 sherpa-onnx 的 C API，處理 Silero、Paraformer 或 SenseVoice，以及 MeloTTS。
- src/agent.cpp、src/stream.hpp 管理 libcurl、SSE、對話和短語切分。
- src/acp.cpp 使用 POSIX 子程序與 ACP v1 stdio。
- test-client/index.html 取自 opencode-akit，保留既有外觀與文字。

### 選用 Chrome 回播驗證

另開不啟用 ACP 的測試程序。準備包含一段合成語音的單聲道 WAV，頭尾各留至少三秒靜音。使用 Google Chrome 和 Node.js 22 以上，執行 `node tests/browser.mjs /path/to/mic.wav 1`。最後的數字是預期的完整播放次數。測試會開啟無頭瀏覽器，用指定音檔當麥克風，檢查 WebRTC 收包、音訊能量及耗時。這項測試會實際呼叫 OpenAI，可能產生費用。一般 CTest 不會呼叫 OpenAI。
