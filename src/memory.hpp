#pragma once
#include "core.hpp"
#include <filesystem>

// Single-user, single-writer text history. Audio and ACP transcripts never enter this file.
class Memory {
  std::filesystem::path file;
  Json turns = Json::array();
  void save() const;

public:
  explicit Memory(std::filesystem::path destination);
  static std::filesystem::path location();
  Json context(const std::string &question) const;
  void remember(std::string user, std::string answer);
  size_t size() const { return turns.size(); }
};
