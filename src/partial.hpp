#pragma once
#include "core.hpp"

struct RecognitionJob {
  Turn turn;
  uint64_t segment;
  Audio audio;
  bool final;
};

// One decoder processes final segments first. A newer preview replaces any waiting preview.
class RecognitionQueue {
  std::mutex lock;
  std::condition_variable ready;
  std::deque<RecognitionJob> finals;
  std::optional<RecognitionJob> preview;

public:
  void put(RecognitionJob job) {
    {
      std::lock_guard guard(lock);
      if (job.final) {
        preview.reset();
        if (finals.size() >= 3)
          finals.pop_front();
        finals.push_back(std::move(job));
      } else {
        preview = std::move(job);
      }
    }
    ready.notify_one();
  }

  RecognitionJob take() {
    std::unique_lock guard(lock);
    ready.wait(guard, [&] { return !finals.empty() || preview; });
    if (!finals.empty()) {
      auto job = std::move(finals.front());
      finals.pop_front();
      return job;
    }
    auto job = std::move(*preview);
    preview.reset();
    return job;
  }
};

struct TranscriptCache {
  uint64_t epoch = 0, segment = 0;
  Audio audio;
  std::string text;

  bool matches(const RecognitionJob &job) const {
    return job.final && !text.empty() && epoch == job.turn.id && segment == job.segment &&
           audio == job.audio;
  }
};
