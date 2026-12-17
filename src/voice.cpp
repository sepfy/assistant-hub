#include "c-api.h"
#include "core.hpp"
#include <filesystem>
namespace {
const SherpaOnnxOfflineRecognizer *stt;
const SherpaOnnxOfflineTts *tts;
const SherpaOnnxVoiceActivityDetector *vad;
std::string require(std::string path) {
  if (!std::filesystem::exists(path))
    throw std::runtime_error("Missing " + path);
  return path;
}
} // namespace
std::string sttBackend() {
  return env("AKIT_STT", "paraformer");
}
void initSpeech() {
  auto root = env("AKIT_MODELS", env("HOME") + "/.cache/akit");
  auto t = root + "/tts/vits-melo-tts-zh_en/";
  auto voice = require(t + "model.onnx"), vocab = require(t + "tokens.txt"),
       lex = require(t + "lexicon.txt"), dict = require(t + "dict");
  auto rules =
      require(t + "phone.fst") + "," + require(t + "date.fst") + "," + require(t + "number.fst");
  SherpaOnnxOfflineRecognizerConfig r{};
  r.feat_config = {16000, 80};
  r.model_config.num_threads = 4;
  r.model_config.provider = "cpu";
  auto backend = sttBackend();
  if (backend != "paraformer" && backend != "sensevoice")
    throw std::runtime_error("AKIT_STT must be paraformer or sensevoice");
  auto dir = root + "/" + backend + "/";
  auto model = require(dir + "model.int8.onnx"), tokens = require(dir + "tokens.txt");
  r.model_config.tokens = tokens.c_str();
  if (backend == "paraformer")
    r.model_config.paraformer.model = model.c_str();
  else
    r.model_config.sense_voice = {model.c_str(), "auto", 1};
  r.decoding_method = "greedy_search";
  stt = SherpaOnnxCreateOfflineRecognizer(&r);
  if (!stt)
    throw std::runtime_error("Failed to initialize STT: " + backend);
  std::cerr << "STT ready: " << backend << std::endl;
  SherpaOnnxOfflineTtsConfig c{};
  c.model.num_threads = 5;
  c.model.provider = "cpu";
  c.max_num_sentences = 1;
  c.rule_fsts = rules.c_str();
  auto &v = c.model.vits;
  v.model = voice.c_str();
  v.tokens = vocab.c_str();
  v.lexicon = lex.c_str();
  v.dict_dir = dict.c_str();
  v.length_scale = 1;
  v.noise_scale = .667;
  v.noise_scale_w = .8;
  tts = SherpaOnnxCreateOfflineTts(&c);
  SherpaOnnxVadModelConfig d{};
  d.sample_rate = 16000;
  d.num_threads = 1;
  d.provider = "cpu";
  float silence = std::clamp(std::stof(env("AKIT_SILENCE_MS", "230")), 100.f, 1000.f) / 1000;
  d.silero_vad = {AKIT_ROOT "/models/silero-vad/silero_vad.onnx", .5f, silence, .16f, 512, 18.f};
  vad = SherpaOnnxCreateVoiceActivityDetector(&d, 30);
  if (!tts || !vad)
    throw std::runtime_error("Model initialization failed");
}
void receiveAudio(const float *pcm, int n, bool reset) {
  if (reset) {
    SherpaOnnxVoiceActivityDetectorReset(vad);
    app.listening = false;
  }
  SherpaOnnxVoiceActivityDetectorAcceptWaveform(vad, pcm, n);
  if (SherpaOnnxVoiceActivityDetectorDetected(vad) && !app.listening.exchange(true)) {
    app.event("input_start");
  }
  while (!SherpaOnnxVoiceActivityDetectorEmpty(vad)) {
    const auto *a = SherpaOnnxVoiceActivityDetectorFront(vad);
    app.transcribing = true;
    app.listening = false;
    app.event("input_stop");
    app.processing = true;
    app.utterances.put({{app.epoch.load(), Clock::now(), {}}, Audio(a->samples, a->samples + a->n)}, 3);
    SherpaOnnxDestroySpeechSegment(a);
    SherpaOnnxVoiceActivityDetectorPop(vad);
  }
}
std::string recognize(const Audio &pcm) {
  auto stream = SherpaOnnxCreateOfflineStream(stt);
  SherpaOnnxAcceptWaveformOffline(stream, 16000, pcm.data(), pcm.size());
  SherpaOnnxDecodeOfflineStream(stt, stream);
  auto result = SherpaOnnxGetOfflineStreamResult(stream);
  std::string text = result && result->text ? result->text : "";
  if (result)
    SherpaOnnxDestroyOfflineRecognizerResult(result);
  SherpaOnnxDestroyOfflineStream(stream);
  return text;
}
Audio speak(std::string text, int sampleRate) {
  SherpaOnnxGenerationConfig config{};
  config.speed = 1.32f;
  config.silence_scale = 1.0f;
  auto a = SherpaOnnxOfflineTtsGenerateWithConfig(tts, text.c_str(), &config, nullptr, nullptr);
  if (!a)
    return {};
  auto res = SherpaOnnxCreateLinearResampler(a->sample_rate, sampleRate, sampleRate == 16000 ? 7200 : 11000, 6);
  auto out = SherpaOnnxLinearResamplerResample(res, a->samples, a->n, 1);
  Audio samples(out->samples, out->samples + out->n);
  SherpaOnnxLinearResamplerResampleFree(out);
  SherpaOnnxDestroyLinearResampler(res);
  SherpaOnnxDestroyOfflineTtsGeneratedAudio(a);
  return samples;
}
void startSpeech() {
  std::thread([] {
    for (;;) {
      auto [turn, a] = app.utterances.take();
      if (turn.id != app.epoch)
        continue;
      auto text = recognize(a);
      if (turn.id != app.epoch || !app.connected)
        continue;
      app.metric("stt_final_ms", turn.end);
      if (text.empty()) {
        app.transcribing = false;
        app.processing = false;
        continue;
      }
      app.interrupt();
      turn.id = app.epoch;
      turn.text = text;
      app.processing = true;
      app.event("recognized", text);
      app.prompts.put(turn);
    }
  }).detach();
  std::thread([] {
    uint64_t first = 0;
    for (;;) {
      auto phrase = app.phrases.take();
      if (phrase.id != app.epoch)
        continue;
      bool last = phrase.text.empty();
      Audio audio;
      if (!last) {
        app.event("synthesizing");
        auto t = Clock::now();
        audio = speak(phrase.text);
        if (phrase.id != app.epoch)
          continue;
        if (audio.empty()) {
          app.event("tts_error");
          continue;
        }
        if (first != phrase.id) {
          app.metric("tts_first_audio_ms", t);
          first = phrase.id;
        }
      }
      app.playback.put({phrase, std::move(audio), last});
    }
  }).detach();
}
