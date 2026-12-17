#include "memory.hpp"
#include "messages.hpp"
#include "stream.hpp"
#include <curl/curl.h>
#include <iomanip>
#include <sstream>
namespace {
struct Request {
  Turn turn;
  Time sent = Clock::now();
  Stream parser;
  std::string full, pending, tool, brief;
  bool first = true, done = false;
  explicit Request(Turn t) : turn(t) {}
  void flush(size_t n) {
    auto part = pending.substr(0, n);
    pending.erase(0, n);
    if (part.find_first_not_of(" \r\n\t") == std::string::npos || turn.id != app.epoch)
      return;
    if (first) {
      first = false;
      app.metric("first_phrase_ms", sent);
    }
    app.phrases.put({turn.id, turn.end, part});
  }
  void delta(std::string text) {
    if (full.empty())
      app.metric("llm_first_text_ms", sent);
    full += text;
    pending += text;
    while (auto n = boundary(pending, first))
      flush(n);
  }
  void event(const Json &e) {
    auto type = e.at("type").get<std::string>();
    if (type == "response.output_text.delta")
      delta(e.at("delta"));
    if (type == "response.completed") {
      auto &r = e.at("response");
      if (r.at("status") != "completed")
        return;
      for (auto &item : r.at("output"))
        if (item.at("type") == "function_call") {
          if (!tool.empty() || !full.empty() || item.at("status") != "completed" ||
              env("ASSISTANT_HUB_ACP").empty())
            throw std::runtime_error("Unexpected tool");
          auto args = Json::parse(item.at("arguments").get<std::string>());
          tool = item.at("name");
          if (tool == "delegate_research" && env("ASSISTANT_HUB_ACP") == "research") {
            if (!args.is_object() || args.size() != 1 || !args.at("brief").is_string())
              throw std::runtime_error("Missing brief");
            brief = args.at("brief");
            if (brief.empty() || brief.size() > 1800)
              throw std::runtime_error("Invalid brief");
          } else if (args != Json::object() ||
                     (tool != "task_status" && tool != "task_result" &&
                      !(tool == "start_project_task" && env("ASSISTANT_HUB_ACP") != "research")))
            throw std::runtime_error("Unsupported tool");
        }
      done = true;
    }
  }
};
size_t writeChunk(char *data, size_t size, size_t count, void *ptr) {
  auto &r = *static_cast<Request *>(ptr);
  if (r.turn.id != app.epoch)
    return 0;
  try {
    r.parser.accept({data, size * count}, [&](const Json &e) { r.event(e); });
    return size * count;
  } catch (...) {
    return 0;
  }
}
int cancelled(void *ptr, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return static_cast<Request *>(ptr)->turn.id != app.epoch;
}
Json tool(std::string name, std::string desc) {
  return {{"type", "function"},
          {"name", name},
          {"description", desc},
          {"strict", true},
          {"parameters",
           {{"type", "object"},
            {"properties", Json::object()},
            {"required", Json::array()},
            {"additionalProperties", false}}}};
}
std::string localTime() {
  auto t = std::time(nullptr);
  std::tm tm{};
  localtime_r(&t, &tm);
  std::ostringstream out;
  out << std::put_time(&tm, i18n::text("time_format").c_str());
  return out.str();
}
std::mutex memoryLock;
std::optional<Memory> memory;
void loop(std::string key) {
  auto c = curl_easy_init();
  curl_slist *headers = nullptr;
  headers = curl_slist_append(headers, ("Authorization: Bearer " + key).c_str());
  headers = curl_slist_append(headers, "Content-Type: application/json");
  curl_easy_setopt(c, CURLOPT_URL, "https://api.openai.com/v1/responses");
  curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeChunk);
  curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, cancelled);
  curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, 18000L);
  curl_easy_setopt(c, CURLOPT_TCP_KEEPALIVE, 1L);
  curl_easy_setopt(c, CURLOPT_TCP_NODELAY, 1L);
  curl_easy_setopt(c, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
  auto tools = Json::array();
  if (!env("ASSISTANT_HUB_ACP").empty()) {
    auto research = tool("delegate_research", i18n::text("research_tool"));
    research["parameters"]["properties"]["brief"] = {{"type", "string"},
                                                     {"description", i18n::text("brief_description")}};
    research["parameters"]["required"] = Json::array({"brief"});
    if (env("ASSISTANT_HUB_ACP") == "research")
      tools.push_back(research);
    if (env("ASSISTANT_HUB_ACP") != "research")
      tools.push_back(tool("start_project_task", i18n::text("project_tool")));
    tools.push_back(tool("task_status", i18n::text("status_tool")));
    tools.push_back(tool("task_result", i18n::text("result_tool")));
  }

  for (;;) {
    Request r(app.prompts.take());
    if (r.turn.id != app.epoch)
      continue;
    Json input;
    {
      std::lock_guard g(memoryLock);
      input = memory->context(r.turn.text);
    }
    input.push_back({{"role", "user"}, {"content", r.turn.text}});
    try {
      const auto &q = r.turn.text;
      auto command = q;
      for (auto mark : {"\u3002", "\uff1f", "\uff01", "?", "!"})
        if (command.ends_with(mark))
          command.resize(command.size() - strlen(mark));
      if (i18n::matches("time", command)) {
        r.delta(localTime());
        r.done = true;
      } else if (i18n::matches("status", command)) {
        r.delta(task("task_status", ""));
        r.done = true;
        r.tool = "task_status";
      } else if (i18n::matches("result", command)) {
        r.tool = "task_result";
        r.delta(task(r.tool, ""));
        r.done = true;
      } else if (i18n::matches("cancel", command)) {
        r.delta(task("cancel", ""));
        r.done = true;
      } else {
        Json body = {{"model", env("VOICE_LLM_MODEL", "gpt-5.4-mini")},
                     {"stream", true},
                     {"store", false},
                     {"max_output_tokens", 256},
                     {"reasoning", {{"effort", "none"}}},
                     {"text", {{"verbosity", "low"}}},
                     {"input", input},
                     {"instructions", i18n::text("assistant_prompt")}};
        if (!tools.empty()) {
          body["instructions"] = body["instructions"].get<std::string>() + i18n::text("tool_prompt");
          if (env("ASSISTANT_HUB_ACP") != "research")
            body["instructions"] = i18n::text("project_prompt");
          body["tools"] = tools;
          body["parallel_tool_calls"] = false;
        }
        auto data = body.dump();
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, data.c_str());
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &r);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, &r);
        auto code = curl_easy_perform(c);
        long status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        if (r.turn.id != app.epoch)
          continue;
        if (code || status != 200 || !r.done)
          throw std::runtime_error("LLM HTTP " + std::to_string(status) + " curl " +
                                   std::to_string(code));
        if (!r.tool.empty())
          r.delta(task(r.tool, r.tool == "delegate_research" ? r.brief : q));
      }
      if (r.full.empty())
        throw std::runtime_error("Empty response");
      if (r.turn.id != app.epoch)
        continue;
      r.flush(r.pending.size());
      try {
        std::lock_guard g(memoryLock);
        memory->remember(q, r.tool == "task_status"
                                ? i18n::text("status_checked")
                                : (r.tool == "task_result" && env("ASSISTANT_HUB_ACP") != "research"
                                       ? i18n::text("result_checked")
                                       : r.full));
      } catch (const std::exception &e) {
        std::cerr << e.what() << std::endl;
        app.event("memory_error", i18n::text("memory_error"));
      }
    } catch (const std::exception &e) {
      std::cerr << e.what() << std::endl;
      r.delta(i18n::text("reply_error"));
    }
    if (r.turn.id != app.epoch)
      continue;
    r.flush(r.pending.size());
    app.event("reply", r.full);
    app.phrases.put({r.turn.id, r.turn.end, ""});
  }
}
} // namespace
void startAgent() {
  auto path = env("VOICE_LLM_KEY_FILE");
  auto key = path.empty() ? env("OPENAI_API_KEY") : readFile(path);
  if (key.empty())
    key = readFile(env("HOME") + "/Documents/oai");
  key.erase(key.find_last_not_of(" \t\r\n") + 1);
  if (key.empty() || key.find_first_of("\r\n") != std::string::npos)
    throw std::runtime_error("Invalid OpenAI key");
  curl_global_init(CURL_GLOBAL_DEFAULT);
  memory.emplace(Memory::location());
  std::cout << "Loaded " << memory->size() << " turns" << std::endl;
  std::thread(loop, key).detach();
}

void rememberResearch(const std::string &topic, const std::string &answer) {
  try {
    std::lock_guard g(memoryLock);
    memory->remember(i18n::text("saved_topic") + topic, i18n::text("saved_summary") + answer);
  } catch (const std::exception &) {
    app.event("memory_error", i18n::text("summary_error"));
  }
}
