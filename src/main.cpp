#include "messages.hpp"
#include "stt.hpp"
#include <csignal>
#include <httplib.h>
#include <random>
Runtime app;
static std::string token;
void Runtime::event(std::string state, std::string text) {
  std::lock_guard guard(lock);
  if (state == "input_start" || state == "input_stop" || state == "closed")
    partial.clear();
  Json e = {{"id", ++serial}, {"state", state}, {"text", text}};
  history.push_back(e);
  if (history.size() > 80)
    history.erase(history.begin());
  if (state == "recognized" || state == "reply") {
    chat.push_back(e);
    if (chat.size() > 30)
      chat.erase(chat.begin());
  }
  if (state.ends_with("_ms"))
    std::cerr << state << " " << text << std::endl;
}
void Runtime::interrupt() {
  ++epoch;
  transcribing = false;
  prompts.clear();
  phrases.clear();
  playback.clear();
  speaking = false;
  processing = false;
}
Json Runtime::status() {
  std::lock_guard guard(lock);
  return {{"enabled", true},
          {"backend", "assistant-hub"},
          {"bindingID", token},
          {"mediaToken", token},
          {"fullDuplex", true},
          {"callID", call},
          {"speaking", speaking.load()},
          {"processing", processing.load()},
          {"connected", connected.load()},
          {"sttMode", "local"},
          {"partial", partial},
          {"sttBackend", sttBackend()},
          {"ttsMode", "local"},
          {"events", history},
          {"conversation", chat}};
}
int main(int argc, char **argv) try {
  signal(SIGPIPE, SIG_IGN);
  if (argc == 2 && std::string(argv[1]) == "--list-stt") {
    for (const auto &id : stt::available())
      std::cout << id << '\n';
    return 0;
  }
  initSpeech();
  if (argc == 2 && std::string(argv[1]) == "--self-test") {
    const auto cases = Json::parse(readFile(ASSISTANT_HUB_ROOT "/tests/speech.json"));
    bool passed = !cases.empty();
    for (const auto &sample : cases) {
      auto t = Clock::now();
      auto audio = speak(sample.at("phrase").get<std::string>(), 16000);
      if (audio.empty())
        throw std::runtime_error("Speech synthesis produced no audio");
      audio.insert(audio.begin(), 3200, 0.f);
      audio.resize(audio.size() + 4000);
      auto text = recognize(audio);
      const auto &expected = sample.at("expected");
      bool ok = std::any_of(expected.begin(), expected.end(), [&](const Json &phrase) {
        return text.find(phrase.get_ref<const std::string &>()) != std::string::npos;
      });
      std::cout << sample.at("language").get<std::string>() << (ok ? " PASS " : " FAIL ") << ms(t)
                << " ms: " << text << std::endl;
      passed &= ok;
    }
    return passed ? 0 : 1;
  }
  i18n::catalog();
  std::random_device rng;
  for (int i = 0; i < 6; i++)
    token += std::to_string(rng()) + ".";
  int port = std::stoi(env("ASSISTANT_HUB_PORT", "41792"));
  auto host = "127.0.0.1:" + std::to_string(port);
  auto page = readFile(ASSISTANT_HUB_ROOT "/test-client/index.html");
  startAgent();
  startMedia();
  startSpeech();
  startAcp();
  httplib::Server server;
  server.set_payload_max_length(32768);
  server.set_pre_routing_handler([&](const httplib::Request &req, httplib::Response &res) {
    res.set_header("Cache-Control", "no-store");
    res.set_header("X-Frame-Options", "DENY");
    auto origin = req.get_header_value("Origin");
    if (req.get_header_value("Host") != host || (!origin.empty() && origin != "http://" + host) ||
        (req.method == "POST" && req.get_header_value("Authorization") != "Bearer " + token)) {
      res.status = 403;
      return httplib::Server::HandlerResponse::Handled;
    }
    return httplib::Server::HandlerResponse::Unhandled;
  });
  server.Get("/", [&](auto &, auto &res) { res.set_content(page, "text/html; charset=utf-8"); });
  server.Get("/test/status",
             [](auto &, auto &res) { res.set_content(app.status().dump(), "application/json"); });
  server.Post("/offer", [](auto &req, auto &res) {
    try {
      auto data = Json::parse(req.body);
      if (data.at("type") != "offer")
        throw std::runtime_error("Bad offer");
      res.set_content(offer(data.at("sdp")).dump(), "application/json");
    } catch (const std::exception &e) {
      res.status = 400;
      res.set_content(e.what(), "text/plain");
    }
  });
  server.Post("/call/stop", [](auto &req, auto &res) {
    auto data = Json::parse(req.body, nullptr, false);
    if (data.is_object() && data["callID"].is_string())
      stopPeer(data["callID"]);
    res.status = 204;
  });
  if (!server.bind_to_port("127.0.0.1", port))
    throw std::runtime_error("Port in use");
  std::cout << "Assistant Hub ready http://" << host << std::endl;
  server.listen_after_bind();
  std::_Exit(0);
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  std::_Exit(1);
}
