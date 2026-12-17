#pragma once
#include "core.hpp"
struct Stream {
  std::string bytes, data;
  template <class F> void accept(std::string_view piece, F dispatch) {
    bytes += piece;
    size_t pos = 0, end;
    while ((end = bytes.find('\n', pos)) != std::string::npos) {
      auto line = bytes.substr(pos, end - pos);
      pos = end + 1;
      if (line.ends_with('\r'))
        line.pop_back();
      if (line.starts_with("data:")) {
        if (!data.empty())
          data += '\n';
        data += line.substr(5);
      }
      if (line.empty() && !data.empty()) {
        if (data != " [DONE]" && data != "[DONE]")
          dispatch(Json::parse(data));
        data.clear();
      }
    }
    bytes.erase(0, pos);
    if (bytes.size() + data.size() > 1024 * 1024)
      throw std::runtime_error("oversize SSE event");
  }
};
// Use UTF-8 boundaries, with shorter lead-in phrases and fewer splits later.
inline size_t boundary(const std::string &s, bool first) {
  size_t count = 0;
  for (size_t i = 0; i < s.size();) {
    size_t start = i++;
    while (i < s.size() && (s[i] & 0xc0) == 0x80)
      ++i;
    auto c = std::string_view(s).substr(start, i - start);
    ++count;
    if (c == "\u3002" || c == "\uff01" || c == "\uff1f" || c == "!" || c == "?" || c == "\n" ||
        (c == "." && i < s.size() && s[i] == ' '))
      return i;
    if (count >= (first ? 6 : 13) &&
        (c == "\uff0c" || c == "\uff1b" || (c == "," && i < s.size() && s[i] == ' ')))
      return i;
    if (count >= (first ? 18 : 36) && (c == " " || c == "\u3001"))
      return i;
    if (count >= 42 && c.size() == 3)
      return i;
  }
  return 0;
}
