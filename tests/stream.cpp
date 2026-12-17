#include "stream.hpp"
#include <stdexcept>
void check(bool ok) {
  if (!ok)
    throw std::runtime_error("stream assertion");
}
int main() {
  Stream s;
  std::vector<std::string> seen;
  std::string wire = ":ping\r\nevent: delta\r\ndata: {\"delta\":\"今天\"}\r\n\r\ndata: "
                     "{\"delta\":\ndata: \"你好\"}\n\ndata: {\"delta\":\"Hello\"}\n\ndata: [DONE]\n\n";
  for (auto ch : wire)
    s.accept({&ch, 1}, [&](Json e) { seen.push_back(e.at("delta")); });
  check(seen == std::vector<std::string>{"今天", "你好", "Hello"});
  check(boundary("如果你現在有時間，後續", true) == std::string("如果你現在有時間，").size());
  check(!boundary("如果你現在有時間，後續", false));
  check(!boundary("價格是 1,234.5", true));
  check(boundary("早安。第二句", true) == 9);
  check(!boundary("你好，", true));
  check(boundary("OK! More", false) == 3);
  check(boundary("Hello, world", true) == 6);
  check(!boundary("Hello, world", false));
  check(!boundary("Price is 1,234.5", true));
  check(boundary("Hi. Next", true) == 3);
  Queue<int> q;
  q.put(1);
  q.clear();
  q.put(2);
  check(q.take() == 2);
}
