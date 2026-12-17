#include "memory.hpp"
#include "messages.hpp"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>
namespace fs = std::filesystem;
namespace {
// Match adjacent Chinese characters and whole ASCII words, including short tool names.
using Words = std::unordered_set<std::string>;
Words terms(const std::string &s) {
  Words out;
  std::string word, previous;
  auto finish = [&] {
    if (word.size() > 1)
      out.insert(word);
    word.clear();
  };
  for (size_t i = 0; i < s.size();) {
    size_t start = i++;
    while (i < s.size() && (s[i] & 192) == 128)
      ++i;
    auto c = s.substr(start, i - start);
    if (c.size() == 1 && std::isalnum(static_cast<unsigned char>(c[0]))) {
      word += char(std::tolower(static_cast<unsigned char>(c[0])));
      previous.clear();
      continue;
    }
    finish();
    if (c.size() == 3 && static_cast<unsigned char>(c[0]) >= 0xe4 &&
        static_cast<unsigned char>(c[0]) <= 0xe9) {
      if (!previous.empty())
        out.insert(previous + c);
      previous = c;
    } else
      previous.clear();
  }
  finish();
  for (const auto &word : i18n::catalog().at("stop_words"))
    out.erase(word.get_ref<const std::string &>());
  return out;
}
std::string clip(std::string s, size_t n) {
  if (s.size() <= n)
    return s;
  while (n && (s[n] & 192) == 128)
    --n;
  s.resize(n);
  return s;
}
} // namespace
fs::path Memory::location() {
  auto override = env("ASSISTANT_HUB_MEMORY_FILE");
  if (override == "off")
    return {};
  if (!override.empty())
    return override;
  // Extra ports and coding sessions do not share the personal assistant's history.
  if (env("ASSISTANT_HUB_PORT", "41792") != "41792" ||
      (!env("ASSISTANT_HUB_ACP").empty() && env("ASSISTANT_HUB_ACP") != "research"))
    return {};
  auto dir = fs::path(env("HOME")) / ".local/state/assistant-hub";
  fs::create_directories(dir);
  if (chmod(dir.c_str(), 0700))
    throw std::runtime_error("Cannot protect memory directory");
  return dir / "history.json";
}
Memory::Memory(fs::path destination) : file(std::move(destination)) {
  if (file.empty() || !fs::exists(file))
    return;
  auto parsed = Json::parse(readFile(file.string()), nullptr, false);
  if (!parsed.is_array())
    throw std::runtime_error("Invalid Assistant Hub history. File preserved.");
  for (auto &t : parsed) {
    if (!t.is_object() || !t["user"].is_string() || !t["assistant"].is_string())
      throw std::runtime_error("Invalid history entry");
  }
  turns = std::move(parsed);
}
void Memory::save() const {
  if (file.empty())
    return;
  auto data = turns.dump() + "\n";
  auto tmp = file.string() + ".XXXXXX";
  int fd = mkstemp(tmp.data());
  if (fd < 0)
    throw std::runtime_error("Cannot create memory file");
  bool ok = true;
  for (size_t pos = 0; pos < data.size();) {
    auto n = write(fd, data.data() + pos, data.size() - pos);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0) {
      ok = false;
      break;
    }
    pos += n;
  }
  if (fsync(fd))
    ok = false;
  if (close(fd))
    ok = false;
  if (!ok || rename(tmp.c_str(), file.c_str())) {
    unlink(tmp.c_str());
    throw std::runtime_error("Cannot save Assistant Hub memory");
  }
}
void Memory::remember(std::string user, std::string answer) {
  if (user.empty() || answer.empty())
    return;
  turns.push_back(
      {{"user", clip(user, 2048)}, {"assistant", clip(answer, 4096)}, {"saved_at", std::time(nullptr)}});
  const size_t limit = file.empty() ? 6 : 1000;
  if (turns.size() > limit)
    turns.erase(turns.begin(), turns.end() - limit);
  save();
}
Json Memory::context(const std::string &question) const {
  Json input = Json::array();
  const size_t recent = turns.size() > 6 ? turns.size() - 6 : 0;
  auto keywords = terms(question);
  std::vector<std::pair<size_t, size_t>> matches;
  for (size_t i = 0; i < recent && !keywords.empty(); ++i) {
    auto text = turns[i]["user"].get<std::string>();
    auto answer = turns[i]["assistant"].get<std::string>();
    size_t score = 0;
    for (auto &w : keywords) {
      auto contains = [&](const std::string &v) {
        return std::search(v.begin(), v.end(), w.begin(), w.end(), [](unsigned char a, unsigned char b) {
                 return std::tolower(a) == b;
               }) != v.end();
      };
      if (contains(text))
        score += 2;
      else if (contains(answer))
        score++;
    }
    if (score >= 2)
      matches.emplace_back(score, i);
  }
  std::sort(matches.rbegin(), matches.rend());
  if (matches.size() > 2)
    matches.resize(2);
  std::sort(matches.begin(), matches.end(), [](auto a, auto b) { return a.second < b.second; });
  auto add = [&](size_t i, bool old) {
    for (auto role : {"user", "assistant"}) {
      auto message = turns[i][role].get<std::string>();
      input.push_back({{"role", role},
                       {"content", old ? i18n::text("earlier_turn") + clip(message, 540) : message}});
    }
  };
  for (auto [score, i] : matches)
    add(i, true);
  for (size_t i = recent; i < turns.size(); ++i)
    add(i, false);
  return input;
}
