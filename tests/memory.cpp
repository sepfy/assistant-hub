#include "memory.hpp"
#include <sys/stat.h>
#include <unistd.h>
void check(bool ok) {
  if (!ok)
    throw std::runtime_error("history check failed");
}
int main() {
  auto p = std::filesystem::temp_directory_path() / ("assistant-hub-history-" + std::to_string(getpid()));
  std::filesystem::create_directory(p);
  auto path = p / "history.json";
  {
    Memory m(path);
    m.remember("我的貓咪叫什麼？", "你的貓咪叫豆花。");
    m.remember("The local project uses WebRTC", "It handles streaming audio.");
    m.remember("私人內容", "這段不要帶出");
    for (int i = 0; i < 6; i++)
      m.remember("問題" + std::to_string(i), "答案");
  }
  struct stat info {};
  check(stat(path.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);
  Memory restored(path);
  auto a = restored.context("你記得我的貓咪嗎？");
  check(a.size() == 14 && a[1]["content"].get<std::string>().find("豆花") != std::string::npos);
  check(a.dump().find("私人內容") == std::string::npos);
  check(restored.context("唱歌").size() == 12);
  auto english = restored.context("Explain WEBRTC");
  check(english.size() == 14);
  check(english[1]["content"].get<std::string>().find("streaming audio") != std::string::npos);
  check(english.dump().find("私人內容") == std::string::npos);
  check(restored.context("weather").size() == 12);
  Memory offline({});
  for (int i = 0; i < 10; i++)
    offline.remember("中文", "hello");
  check(offline.size() == 6);
  std::filesystem::remove(path);
  std::filesystem::remove(p);
}
