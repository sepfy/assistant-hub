#include "stt.hpp"
#include "c-api.h"
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>

namespace stt {
namespace {
struct Model {
  std::string architecture, file;
};

std::map<std::string, Model> catalog() {
  const std::string path = ASSISTANT_HUB_ROOT "/models/stt.json";
  std::ifstream input(path);
  if (!input)
    throw std::runtime_error("Cannot read " + path);
  using Json = nlohmann::json;
  std::set<std::string> ids;
  auto data = Json::parse(input, [&](int depth, Json::parse_event_t event, Json &value) {
    if (depth == 1 && event == Json::parse_event_t::key && !ids.insert(value.get<std::string>()).second)
      throw std::runtime_error("Duplicate STT entry: " + value.dump());
    return true;
  });
  if (!data.is_object() || data.empty())
    throw std::runtime_error("Expected a nonempty STT catalog in " + path);
  std::map<std::string, Model> models;
  const std::string allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
  for (const auto &[id, entry] : data.items()) {
    Model model{entry.at("architecture").get<std::string>(), entry.at("model_file").get<std::string>()};
    if (id.empty() || id.find_first_not_of(allowed) != std::string::npos || model.file.empty() ||
        model.file.starts_with('.') || model.file.find_first_not_of(allowed + ".") != std::string::npos)
      throw std::runtime_error("Invalid STT entry in " + path + ": " + id);
    models.emplace(id, std::move(model));
  }
  return models;
}

template <class T, auto Destroy> using Handle = std::unique_ptr<const T, decltype(Destroy)>;

class SherpaOffline final : public Recognizer {
  Handle<SherpaOnnxOfflineRecognizer, SherpaOnnxDestroyOfflineRecognizer> engine{
      nullptr, SherpaOnnxDestroyOfflineRecognizer};

public:
  SherpaOffline(const std::string &name, const Model &spec, const std::string &root) : Recognizer(name) {
    auto dir = root + "/" + id + "/";
    auto model = dir + spec.file, tokens = dir + "tokens.txt";
    SherpaOnnxOfflineRecognizerConfig config{};
    config.feat_config = {16000, 80};
    config.model_config.num_threads = 4;
    config.model_config.provider = "cpu";
    config.model_config.tokens = tokens.c_str();
    config.decoding_method = "greedy_search";
    if (spec.architecture == "paraformer")
      config.model_config.paraformer.model = model.c_str();
    else if (spec.architecture == "sensevoice")
      config.model_config.sense_voice = {model.c_str(), "auto", 1};
    else
      throw std::runtime_error("Unsupported STT architecture: " + spec.architecture);
    for (const auto &path : {model, tokens})
      if (!std::filesystem::is_regular_file(path) || !std::filesystem::file_size(path))
        throw std::runtime_error("Missing or empty " + path + ". Run ASSISTANT_HUB_STT=" + id +
                                 " ./scripts/models.sh");
    engine.reset(SherpaOnnxCreateOfflineRecognizer(&config));
    if (!engine)
      throw std::runtime_error("Failed to initialize STT: " + id);
  }

  std::string transcribe(std::span<const float> pcm) override {
    if (pcm.empty())
      return {};
    Handle<SherpaOnnxOfflineStream, SherpaOnnxDestroyOfflineStream> stream{
        SherpaOnnxCreateOfflineStream(engine.get()), SherpaOnnxDestroyOfflineStream};
    if (!stream)
      throw std::runtime_error("Cannot create STT stream: " + id);
    SherpaOnnxAcceptWaveformOffline(stream.get(), 16000, pcm.data(), pcm.size());
    SherpaOnnxDecodeOfflineStream(engine.get(), stream.get());
    Handle<SherpaOnnxOfflineRecognizerResult, SherpaOnnxDestroyOfflineRecognizerResult> result{
        SherpaOnnxGetOfflineStreamResult(stream.get()), SherpaOnnxDestroyOfflineRecognizerResult};
    return result && result->text ? result->text : "";
  }
};
} // namespace

std::vector<std::string> available() {
  std::vector<std::string> ids;
  for (const auto &[id, model] : catalog())
    ids.push_back(id);
  return ids;
}

std::unique_ptr<Recognizer> load(const std::string &id, const std::string &root) {
  auto models = catalog();
  auto it = models.find(id);
  if (it == models.end())
    throw std::runtime_error("Unknown ASSISTANT_HUB_STT=" + id +
                             ". Use --list-stt to see available models.");
  return std::make_unique<SherpaOffline>(id, it->second, root);
}
} // namespace stt
