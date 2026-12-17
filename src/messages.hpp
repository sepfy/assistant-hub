#pragma once
#include "core.hpp"
#include <algorithm>
#include <format>

namespace i18n {
inline const Json &catalog() {
  static const Json data = Json::parse(readFile(ASSISTANT_HUB_ROOT "/locales/zh-TW.json"));
  return data;
}

inline const std::string &text(const char *key) {
  return catalog().at(key).get_ref<const std::string &>();
}

inline bool matches(const char *key, const std::string &command) {
  const auto &aliases = catalog().at(key);
  return std::find(aliases.begin(), aliases.end(), command) != aliases.end();
}

template <class... Args> std::string format(const char *key, Args... args) {
  return std::vformat(text(key), std::make_format_args(args...));
}
} // namespace i18n
