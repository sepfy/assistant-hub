#include "messages.hpp"
#include "stream.hpp"
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <random>
#include <set>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
namespace {
// One persistent stdio session. Only a terminal can answer permission requests.
std::mutex state;
std::string summary, approval, decision;
bool busy = false, cancelled = false;
struct Job {
  std::string text;
  bool research;
};
Queue<Job> jobs;
Time started, lastReport;
std::string phase, result;
unsigned serial = 0;
int steps = 0, completed = 0;

std::set<std::string> calls, finished, failed;
std::string progress() {
  if (!busy)
    return summary.empty() ? i18n::text("idle") : summary;
  if (cancelled)
    return i18n::text("cancel_pending");
  if (!approval.empty())
    return i18n::text("approval_required");
  std::string s = phase;
  if (steps)
    s += i18n::format("steps", steps, completed);
  if (!calls.empty())
    s += i18n::format("tools", finished.size(), calls.size());
  if (!failed.empty())
    s += i18n::format("failures", failed.size());
  return s + i18n::format("elapsed", ms(started) / 1000);
}
std::string spoken(std::string s) {
  // Keep links and citations in the on-screen transcript.
  auto marker = s.rfind(i18n::text("summary_marker"));
  if (marker != std::string::npos)
    s.erase(0, marker + i18n::text("summary_marker").size());
  s.erase(0, s.find_first_not_of(" *#\t\n\r"));
  auto cut = std::min({s.find("http"), s.find(i18n::text("sources")), s.find("```"), s.find("\n"),
                       size_t(360), s.size()});
  while (cut && cut < s.size() && (s[cut] & 192) == 128)
    --cut;
  s.resize(cut);
  std::erase_if(s, [](char c) { return c == '*' || c == '#' || c == '`'; });
  s.erase(s.find_last_not_of(" \t\r\n") + 1);
  return s.empty() ? i18n::text("read_transcript") : s;
}
void update(const Json &u, std::string &output) {
  auto type = u.value("sessionUpdate", "");
  std::lock_guard g(state);
  if (type == "agent_message_chunk") {
    auto &c = u.at("content");
    if (c.value("type", "") == "text" && output.size() < 12000)
      output += c.at("text").get<std::string>();
    phase = i18n::text("drafting");
    return;
  }
  if (type == "plan" && u.contains("entries") && u["entries"].is_array()) {
    steps = u["entries"].size();
    completed = 0;
    for (auto &e : u["entries"])
      if (e.value("status", "") == "completed")
        ++completed;
    phase = i18n::text("executing");
  } else if (type == "tool_call" || type == "tool_call_update") {
    auto id = u.value("toolCallId", "");
    if (id.empty())
      return;
    calls.insert(id);
    auto status = u.value("status", "pending"), title = u.value("title", ""), kind = u.value("kind", "");
    if (status == "completed" || status == "failed") {
      finished.insert(id);
      if (status == "failed")
        failed.insert(id);
      phase = finished.size() == calls.size() ? i18n::text("organizing") : i18n::text("tools_running");
    } else if (kind == "search" || title.find("websearch") != std::string::npos ||
               title.starts_with("Exa Web Search"))
      phase = i18n::text("searching");
    else if (kind == "fetch" || title.find("webfetch") != std::string::npos)
      phase = i18n::text("fetching");
    else
      phase = i18n::text("using_tool");
  } else
    return;
  app.event("task_progress", progress());
}
void notify(unsigned job, std::string text, bool final) {
  while (app.connected) {
    auto id = app.epoch.load();
    {
      std::lock_guard g(state);
      if (serial != job || (!final && (!busy || cancelled)))
        return;
    }
    if (!app.processing && !app.listening && !app.transcribing && !app.speaking && id == app.epoch) {
      if (!final)
        app.event("reply", text);
      auto now = Clock::now();
      bool first = true;
      while (text.find_first_not_of(" \t\r\n") != std::string::npos && id == app.epoch) {
        auto n = boundary(text, first);
        if (n == 0)
          n = text.size();
        app.phrases.put({id, now, text.substr(0, n)});
        first = false;
        text.erase(0, n);
      }
      app.phrases.put({id, now, ""});
      return;
    }
    if (!final)
      return;
    std::this_thread::sleep_for(100ms);
  }
}
void reporter() {
  for (;;) {
    std::this_thread::sleep_for(500ms);
    std::string msg;
    unsigned job;
    {
      std::lock_guard g(state);
      if (!busy || cancelled || !approval.empty() || !app.connected || ms(lastReport) < 25000)
        continue;
      lastReport = Clock::now();
      msg = progress();
      job = serial;
    }
    notify(job, msg, false);
  }
}
struct Child {
  int in = -1, out = -1;
  pid_t pid = -1;
  std::string pending, id;
  ~Child() { closeAgent(); }
  void closeAgent() {
    if (in >= 0)
      close(in);
    if (out >= 0)
      close(out);
    in = out = -1;
    if (pid > 0) {
      kill(pid, SIGTERM);
      for (int i = 0; i < 20; i++) {
        if (waitpid(pid, nullptr, WNOHANG) != 0) {
          pid = -1;
          break;
        }
        std::this_thread::sleep_for(25ms);
      }
      if (pid > 0) {
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        pid = -1;
      }
    }
    id.clear();
    pending.clear();
  }
  void launch() {
    std::string name = env("ASSISTANT_HUB_ACP");
    std::string bin = name == "codex" ? "codex-acp" : name == "claude" ? "claude-agent-acp" : "opencode";
    if (name == "research")
      bin = ASSISTANT_HUB_ROOT "/scripts/research-agent.sh";
    char mode[] = "acp";
    char *args[] = {bin.data(), name == "opencode" ? mode : nullptr, nullptr};
    int a[2], b[2];
    if (pipe2(a, O_CLOEXEC))
      throw std::runtime_error("pipe");
    if (pipe2(b, O_CLOEXEC)) {
      close(a[0]);
      close(a[1]);
      throw std::runtime_error("pipe");
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, a[0], 0);
    posix_spawn_file_actions_adddup2(&actions, b[1], 1);
    pid_t p;
    int err = posix_spawnp(&p, bin.c_str(), &actions, nullptr, args, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(a[0]);
    close(b[1]);
    in = a[1];
    out = b[0];
    if (err)
      throw std::runtime_error("Cannot launch " + bin);
    pid = p;
    auto init = rpc(1, "initialize", {{"protocolVersion", 1}, {"clientCapabilities", Json::object()}});
    if (init.at("protocolVersion") != 1)
      throw std::runtime_error("Unsupported ACP version");
    auto session = rpc(2, "session/new",
                       {{"cwd", name == "research" ? env("HOME") + "/.local/state/assistant-hub/research/work"
                                                   : std::filesystem::current_path().string()},
                        {"mcpServers", Json::array()}});
    id = session.at("sessionId");
  }
  void send(Json j) {
    j["jsonrpc"] = "2.0";
    auto line = j.dump() + "\n";
    size_t pos = 0;
    while (pos < line.size()) {
      auto n = write(in, line.data() + pos, line.size() - pos);
      if (n <= 0)
        throw std::runtime_error("ACP write failed");
      pos += n;
    }
  }
  Json rpc(int seq, std::string method, Json params, std::string *output = nullptr) {
    send({{"id", seq}, {"method", method}, {"params", params}});
    auto deadline = Clock::now() + (output ? 1800s : 60s);
    bool stopping = false;
    for (;;) {
      if (Clock::now() > deadline)
        throw std::runtime_error("ACP timed out");
      bool stop;
      {
        std::lock_guard g(state);
        stop = cancelled;
      }
      if (stop && !output)
        throw std::runtime_error("Cancelled startup");
      if (stop && !stopping) {
        send({{"method", "session/cancel"}, {"params", {{"sessionId", id}}}});
        stopping = true;
        deadline = Clock::now() + 10s;
      }
      size_t end = pending.find('\n');
      if (end == std::string::npos) {
        pollfd p{out, POLLIN, 0};
        if (poll(&p, 1, 100) <= 0)
          continue;
        char buf[8192];
        auto n = read(out, buf, sizeof buf);
        if (n <= 0)
          throw std::runtime_error("ACP disconnected");
        pending.append(buf, n);
        if (pending.size() > 4 * 1024 * 1024)
          throw std::runtime_error("Oversize ACP response");
        continue;
      }
      auto m = Json::parse(pending.substr(0, end));
      pending.erase(0, end + 1);
      if (!m.contains("method")) {
        if (m.contains("id") && m["id"] == seq)
          return m.at("result");
        continue;
      }
      auto &args = m["params"];
      bool match = output && args.is_object() && args.value("sessionId", "") == id;
      if (m.contains("id")) {
        if (m["method"] == "session/request_permission" && match && !stopping)
          permission(m["id"], args);
        else
          send({{"id", m["id"]}, {"error", {{"code", -32601}, {"message", "Unsupported request"}}}});
      } else if (match && m["method"] == "session/update" && !stopping) {
        auto &u = args.at("update");
        update(u, *output);
      }
    }
  }
  void permission(Json request, Json params) {
    std::string once;
    for (auto &o : params.at("options"))
      if (o["kind"] == "allow_once")
        once = o.at("optionId");
    Json result = {{"outcome", "cancelled"}};
    if (isatty(0) && !once.empty()) {
      {
        std::lock_guard g(state);
        approval = std::to_string(100000 + std::random_device{}() % 900000);
        decision.clear();
        std::cerr << "ACP " << params.at("toolCall").dump() << "\n/allow " << approval
                  << " or /deny (60s)\n";
      }
      app.event("reply", i18n::text("approval_notice"));
      for (int i = 0; i < 600; i++) {
        std::this_thread::sleep_for(100ms);
        std::lock_guard g(state);
        if (cancelled || !decision.empty())
          break;
      }
      std::lock_guard g(state);
      if (!cancelled && decision == "yes")
        result = {{"outcome", "selected"}, {"optionId", once}};
      approval.clear();
      decision.clear();
    }
    send({{"id", request}, {"result", {{"outcome", result}}}});
  }
};
void worker() {
  Child agent;
  int seq = 3;
  for (;;) {
    auto job = jobs.take();
    auto prompt = job.text;
    if (job.research)
      prompt = i18n::text("research_prompt") + prompt;
    std::string output, reply;
    try {
      if (job.research)
        agent.closeAgent();
      if (agent.pid < 0)
        agent.launch();
      {
        std::lock_guard g(state);
        phase = job.research ? i18n::text("analyzing") : i18n::text("working");
      }
      auto r = agent.rpc(
          seq++, "session/prompt",
          {{"sessionId", agent.id}, {"prompt", Json::array({{{"type", "text"}, {"text", prompt}}})}},
          &output);
      auto reason = r.at("stopReason").get<std::string>();
      if (reason == "cancelled")
        reply = i18n::text("cancelled");
      else if (reason != "end_turn")
        reply = i18n::text("incomplete");
      else {
        if (output.size() > 12000) {
          size_t n = 12000;
          while (n && (output[n] & 192) == 128)
            --n;
          output.resize(n);
        }
        reply = i18n::text("reply_prefix") + (output.empty() ? i18n::text("no_text") : output);
      }
    } catch (const std::exception &) {
      agent.closeAgent();
      std::lock_guard g(state);
      reply = cancelled ? i18n::text("unconfirmed") : i18n::text("unknown_status");
    }
    if (job.research)
      agent.closeAgent();
    auto answer =
        reply.starts_with(i18n::text("reply_prefix")) && !output.empty() ? spoken(output) : reply;
    unsigned done;
    {
      std::lock_guard g(state);
      busy = false;
      summary = reply.starts_with(i18n::text("reply_prefix")) ? i18n::text("replay_hint") : reply;
      result = answer;
      done = serial;
    }
    if (job.research && reply.starts_with(i18n::text("reply_prefix")) && !output.empty()) {
      auto marker = output.rfind(i18n::text("summary_marker"));
      if (marker != std::string::npos)
        reply = i18n::text("reply_prefix") + output.substr(marker);
      rememberResearch(job.text, answer);
    }
    app.event("reply", reply);
    std::cerr << "ACP " << Json(reply).dump() << std::endl;
    notify(done, job.research ? answer : summary, true);
  }
}
} // namespace
std::string task(std::string action, std::string text) {
  std::lock_guard g(state);
  if (action == "cancel") {
    if (!busy)
      return i18n::text("no_job");
    cancelled = true;
    return i18n::text("cancel_sent");
  }
  if (action == "task_status" || action == "task_result") {
    lastReport = Clock::now();
    if (action == "task_result" && !busy && !result.empty())
      return result;
    return progress();
  }
  bool research = action == "delegate_research";
  if ((!research && action != "start_project_task") || env("ASSISTANT_HUB_ACP").empty() ||
      (!research && env("ASSISTANT_HUB_ACP") == "research"))
    return i18n::text("disabled");
  if (busy)
    return i18n::text("busy") + progress();
  busy = true;
  cancelled = false;
  serial++;
  steps = completed = 0;
  calls.clear();
  finished.clear();
  failed.clear();
  phase = i18n::text("starting");
  started = lastReport = Clock::now();
  if (research)
    app.event("reply", i18n::text("topic_prefix") + text);
  jobs.put({text, research});
  return research ? i18n::text("research_started") : i18n::text("task_started");
}
void startAcp() {
  auto name = env("ASSISTANT_HUB_ACP");
  if (name.empty())
    return;
  if (name != "research" && name != "opencode" && name != "codex" && name != "claude")
    throw std::runtime_error("Unknown ASSISTANT_HUB_ACP");
  std::thread(worker).detach();
  std::thread(reporter).detach();
  std::thread([] {
    std::string line;
    while (std::getline(std::cin, line)) {
      if (line == "/cancel")
        task("cancel", "");
      else if (line == "/status")
        std::cerr << Json(task("task_status", "")).dump() << std::endl;
      else if (line.starts_with("/task "))
        std::cerr << task(env("ASSISTANT_HUB_ACP") == "research" ? "delegate_research" : "start_project_task",
                          line.substr(6))
                  << std::endl;
      else {
        std::lock_guard g(state);
        if (approval.empty())
          continue;
        if (line == "/deny")
          decision = "no";
        if (line == "/allow " + approval)
          decision = "yes";
      }
    }
  }).detach();
}
