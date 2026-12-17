#pragma once
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace stt {
class Recognizer {
public:
  explicit Recognizer(std::string name) : id(std::move(name)) {}
  virtual ~Recognizer() = default;
  const std::string id;
  virtual std::string transcribe(std::span<const float> mono16k) = 0;
};

std::vector<std::string> available();
std::unique_ptr<Recognizer> load(const std::string &id, const std::string &root);
} // namespace stt
