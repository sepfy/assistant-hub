#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <iostream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <thread>
#include <vector>
using Json = nlohmann::json;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
using Audio = std::vector<float>;
inline int ms(Time t) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count();
}
inline std::string env(const char *key, std::string fallback = {}) {
  auto v = getenv(key);
  return v && *v ? v : fallback;
}
inline std::string readFile(std::string path) {
  std::ifstream in(path);
  if (!in)
    throw std::runtime_error("Cannot read " + path);
  return {std::istreambuf_iterator<char>(in), {}};
}

template <class T> struct Queue {
  std::mutex lock;
  std::condition_variable ready;
  std::deque<T> items;
  void put(T item, size_t bound = 32) {
    {
      std::lock_guard guard(lock);
      if (items.size() >= bound)
        items.pop_front();
      items.push_back(std::move(item));
    }
    ready.notify_one();
  }
  T take() {
    std::unique_lock guard(lock);
    ready.wait(guard, [&] { return !items.empty(); });
    auto x = std::move(items.front());
    items.pop_front();
    return x;
  }
  void clear() {
    std::lock_guard guard(lock);
    items.clear();
  }
};
struct Turn {
  uint64_t id;
  Time end;
  std::string text;
};
struct Utterance {
  Turn turn;
  Audio audio;
};
struct Playback {
  Turn turn;
  Audio audio;
  bool last;
};
struct Packet {
  int track;
  std::vector<uint8_t> bytes;
};
struct Runtime {
  std::atomic<uint64_t> epoch{0};
  std::atomic<bool> connected{false}, speaking{false}, processing{false}, listening{false},
      transcribing{false};
  std::atomic<int> track{-1}, pc{-1};
  Queue<Packet> packets;
  Queue<Utterance> utterances;
  Queue<Turn> prompts, phrases;
  Queue<Playback> playback;
  std::mutex lock;
  Json history = Json::array(), chat = Json::array();
  int serial = 0;
  std::string call;
  void event(std::string state, std::string text = {});
  void metric(std::string key, Time start) { event(key, std::to_string(ms(start))); }
  Json status();
  void interrupt();
};
extern Runtime app;
void startMedia();
void startSpeech();
void startAgent();
void stopPeer(std::string call);
Json offer(std::string sdp);
void receiveAudio(const float *pcm, int n, bool reset);
Audio speak(std::string text, int sampleRate = 24000);
std::string recognize(const Audio &pcm);
std::string sttBackend();
void initSpeech();
void startAcp();
std::string task(std::string action, std::string text);

void rememberResearch(const std::string &topic, const std::string &answer);
