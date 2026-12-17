#include "partial.hpp"
#include <stdexcept>

void check(bool ok) {
  if (!ok)
    throw std::runtime_error("Partial recognition assertion failed");
}

int main() {
  RecognitionQueue jobs;
  RecognitionJob first{{7, {}, {}}, 1, {0.25f}, false};
  auto latest = first;
  latest.audio.push_back(0.5f);
  jobs.put(first);
  jobs.put(latest);
  check(jobs.take().audio == latest.audio);

  auto final = latest;
  final.final = true;
  auto next = first;
  ++next.segment;
  jobs.put(latest);
  jobs.put(final);
  jobs.put(next);
  check(jobs.take().final);
  check(jobs.take().segment == next.segment);

  TranscriptCache cache{7, 1, latest.audio, "hello"};
  check(cache.matches(final));
  check(!cache.matches(latest));
  auto changed = final;
  changed.audio.back() = 0.125f;
  check(!cache.matches(changed));
  changed = final;
  changed.audio.push_back(0);
  check(!cache.matches(changed));
  changed = final;
  ++changed.segment;
  check(!cache.matches(changed));
  changed = final;
  ++changed.turn.id;
  check(!cache.matches(changed));
  cache.text.clear();
  check(!cache.matches(final));
}
