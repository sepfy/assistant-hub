#include "c-api.h"
#include "core.hpp"
#include "partial.hpp"
#include "stt.hpp"
#include <cmath>
#include <filesystem>
namespace {
std::unique_ptr<stt::Recognizer> recognizer;
const SherpaOnnxOfflineTts *tts;
const SherpaOnnxVoiceActivityDetector *vad, *earlyVad;
RecognitionQueue jobs;
size_t partialSamples;
Audio prefix;
size_t nextPreview;
bool paused, resumed;

std::string require(std::string path) {
  if (!std::filesystem::exists(path))
    throw std::runtime_error("Missing " + path);
  return path;
}
} // namespace
std::string sttBackend() {
  return recognizer->id;
}
void initSpeech() {
  auto root = env("ASSISTANT_HUB_MODELS", env("HOME") + "/.cache/assistant-hub");
  recognizer = stt::load(env("ASSISTANT_HUB_STT", "paraformer"), root);
  std::cerr << "STT ready: " << sttBackend() << std::endl;
  auto t = root + "/tts/vits-melo-tts-zh_en/";
  auto voice = require(t + "model.onnx"), vocab = require(t + "tokens.txt"),
       lex = require(t + "lexicon.txt"), dict = require(t + "dict");
  auto rules =
      require(t + "phone.fst") + "," + require(t + "date.fst") + "," + require(t + "number.fst");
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
  float silence = std::clamp(std::stof(env("ASSISTANT_HUB_SILENCE_MS", "230")), 100.f, 1000.f) / 1000;
  d.silero_vad = {
      ASSISTANT_HUB_ROOT "/models/silero-vad/silero_vad.onnx", .5f, silence, .16f, 512, 18.f};
  vad = SherpaOnnxCreateVoiceActivityDetector(&d, 30);
  int interval = std::stoi(env("ASSISTANT_HUB_PARTIAL_MS", "300"));
  if (interval != 0 && (interval < 100 || interval > 5000))
    throw std::runtime_error("ASSISTANT_HUB_PARTIAL_MS must be 0 or 100-5000");
  partialSamples = interval * 16;
  // Four 32 ms Silero windows earlier keeps the candidate's sample boundary aligned.
  if (partialSamples && silence >= .20f) {
    d.silero_vad.min_silence_duration = (std::lround(silence * 1000) - 128) / 1000.f;
    earlyVad = SherpaOnnxCreateVoiceActivityDetector(&d, 30);
    if (!earlyVad)
      throw std::runtime_error("Early VAD initialization failed");
  }
  if (!tts || !vad)
    throw std::runtime_error("Model initialization failed");
}
namespace {
Audio popSegment(const SherpaOnnxVoiceActivityDetector *detector) {
  const auto *segment = SherpaOnnxVoiceActivityDetectorFront(detector);
  Audio samples(segment->samples, segment->samples + segment->n);
  SherpaOnnxDestroySpeechSegment(segment);
  SherpaOnnxVoiceActivityDetectorPop(detector);
  return samples;
}

void submit(Audio samples, bool final) {
  jobs.put({{app.epoch.load(), Clock::now(), {}}, app.segment.load(), std::move(samples), final});
}
} // namespace

void receiveAudio(const float *pcm, int n, bool reset) {
  if (reset) {
    SherpaOnnxVoiceActivityDetectorReset(vad);
    if (earlyVad)
      SherpaOnnxVoiceActivityDetectorReset(earlyVad);
    app.listening = false;
    prefix.clear();
    paused = resumed = false;
  }
  if (partialSamples) {
    if (prefix.size() < 18 * 16000)
      prefix.insert(prefix.end(), pcm, pcm + n);
    // Keep the onset while Silero is still confirming speech.
    if (!app.listening && prefix.size() > 4800)
      prefix.erase(prefix.begin(), prefix.end() - 4800);
  }
  SherpaOnnxVoiceActivityDetectorAcceptWaveform(vad, pcm, n);
  if (SherpaOnnxVoiceActivityDetectorDetected(vad) && !app.listening.exchange(true)) {
    ++app.segment;
    paused = resumed = false;
    nextPreview = prefix.size() + partialSamples;
    app.event("input_start");
  }
  if (earlyVad) {
    SherpaOnnxVoiceActivityDetectorAcceptWaveform(earlyVad, pcm, n);
    if (paused && SherpaOnnxVoiceActivityDetectorDetected(earlyVad)) {
      // After a short pause the early detector only sees the suffix. Keep using full prefixes.
      paused = false;
      resumed = true;
    }
    while (!SherpaOnnxVoiceActivityDetectorEmpty(earlyVad)) {
      auto candidate = popSegment(earlyVad);
      if (!resumed && app.listening && SherpaOnnxVoiceActivityDetectorEmpty(vad)) {
        paused = true;
        submit(std::move(candidate), false);
      }
    }
  }
  while (!SherpaOnnxVoiceActivityDetectorEmpty(vad)) {
    app.transcribing = true;
    app.listening = false;
    app.event("input_stop");
    app.processing = true;
    submit(popSegment(vad), true);
    prefix.clear();
    paused = false;
  }
  if (partialSamples && app.listening && !paused && prefix.size() >= nextPreview) {
    submit(prefix, false);
    nextPreview = prefix.size() + partialSamples;
  }
}
std::string recognize(const Audio &pcm) {
  return recognizer->transcribe(pcm);
}
Audio speak(std::string text, int sampleRate) {
  SherpaOnnxGenerationConfig config{};
  config.speed = 1.32f;
  config.silence_scale = 1.0f;
  auto a = SherpaOnnxOfflineTtsGenerateWithConfig(tts, text.c_str(), &config, nullptr, nullptr);
  if (!a)
    return {};
  auto res =
      SherpaOnnxCreateLinearResampler(a->sample_rate, sampleRate, sampleRate == 16000 ? 7200 : 11000, 6);
  auto out = SherpaOnnxLinearResamplerResample(res, a->samples, a->n, 1);
  Audio samples(out->samples, out->samples + out->n);
  SherpaOnnxLinearResamplerResampleFree(out);
  SherpaOnnxDestroyLinearResampler(res);
  SherpaOnnxDestroyOfflineTtsGeneratedAudio(a);
  return samples;
}
void startSpeech() {
  std::thread([] {
    TranscriptCache cache;
    for (;;) {
      auto job = jobs.take();
      auto &turn = job.turn;
      if (turn.id != app.epoch || !app.connected)
        continue;
      const bool reuse = cache.matches(job);
      std::string text;
      try {
        text = reuse ? cache.text : recognize(job.audio);
      } catch (const std::exception &e) {
        std::cerr << "STT failed: " << e.what() << std::endl;
      }
      if (turn.id != app.epoch || !app.connected)
        continue;
      if (!job.final) {
        cache = {turn.id, job.segment, std::move(job.audio), std::move(text)};
        std::lock_guard guard(app.lock);
        if (app.listening && app.connected && app.epoch == turn.id && app.segment == job.segment &&
            !cache.text.empty())
          app.partial = cache.text;
        continue;
      }
      cache = {};
      if (reuse)
        app.event("stt_reused");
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
