#include "core.hpp"
#include <arpa/inet.h>
#include <opus/opus.h>
#include <random>
#include <regex>
#include <rtc/rtc.h>
namespace {
std::mutex session;
std::atomic<Time> lastAudio;
std::atomic<int> gathered{-1}, payload{111};
constexpr uint32_t ssrc = 0x41544b54;
void clear() {
  int pc = app.pc.exchange(-1);
  int tr = app.track.exchange(-1);
  app.connected = false;
  app.interrupt();
  app.packets.clear();
  app.listening = false;
  if (tr >= 0)
    rtcDeleteTrack(tr);
  if (pc >= 0) {
    rtcClosePeerConnection(pc);
    rtcDeletePeerConnection(pc);
  }
  std::lock_guard guard(app.lock);
  app.call.clear();
}
void incoming(int tr, const char *data, int n, void *) {
  if (n < 13 || n > 4096 || tr != app.track)
    return;
  auto bytes = reinterpret_cast<const uint8_t *>(data);
  if ((bytes[0] >> 6) != 2 || (bytes[1] & 127) != payload)
    return;
  lastAudio = Clock::now();
  app.packets.put({tr, {bytes, bytes + n}}, 50);
}
void decode() {
  int error;
  auto decoder = opus_decoder_create(16000, 1, &error);
  int previous = -1;
  for (;;) {
    auto [tr, b] = app.packets.take();
    if (tr != app.track)
      continue;
    // Skip CSRCs, RFC 8285 extensions and trailing padding before libopus.
    size_t pos = 12 + 4 * (b[0] & 15), end = b.size();
    if (b[0] & 16) {
      if (pos + 4 > end)
        continue;
      pos += 4 + 4 * (b[pos + 2] * 256 + b[pos + 3]);
    }
    if (b[0] & 32) {
      if (b.back() > end)
        continue;
      end -= b.back();
    }
    if (pos >= end)
      continue;
    bool reset = previous != tr;
    if (reset)
      opus_decoder_ctl(decoder, OPUS_RESET_STATE);
    float frames[1920];
    int n = opus_decode_float(decoder, b.data() + pos, end - pos, frames, 1920, 0);
    if (n > 0 && tr == app.track) {
      receiveAudio(frames, n, reset);
      previous = tr;
    }
  }
}
void transmit() {
  int err;
  auto encoder = opus_encoder_create(24000, 1, OPUS_APPLICATION_VOIP, &err);
  opus_encoder_ctl(encoder, OPUS_SET_BITRATE(32000));
  uint16_t seq = std::random_device{}();
  uint32_t timestamp = std::random_device{}();
  Time next{};
  uint64_t lastTurn = 0;
  int previous = -1;
  for (;;) {
    auto [turn, a, last] = app.playback.take();
    int tr = app.track;
    if (tr < 0 || turn.id != app.epoch)
      continue;
    if (last) {
      app.speaking = false;
      app.processing = false;
      app.event("speech_done");
      continue;
    }
    if (previous != tr || turn.id != lastTurn) {
      opus_encoder_ctl(encoder, OPUS_RESET_STATE);
      previous = tr;
    }
    auto now = Clock::now();
    if (next < now - 20ms) {
      if (lastTurn)
        timestamp +=
            uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(now - next).count() * 48);
      next = now;
    }
    a.resize((a.size() + 479) / 480 * 480);
    for (size_t p = 0; p < a.size(); p += 480) {
      if (next > Clock::now())
        std::this_thread::sleep_until(next);
      if (turn.id != app.epoch || tr != app.track)
        break;
      if (app.listening || app.transcribing) {
        while ((app.listening || app.transcribing) && turn.id == app.epoch)
          std::this_thread::sleep_for(10ms);
        next = Clock::now();
      }
      if (turn.id != app.epoch)
        break;
      unsigned char packet[1400] = {
          128, static_cast<unsigned char>(payload | (turn.id != lastTurn ? 128 : 0))};
      auto s = htons(seq++);
      auto ts = htonl(timestamp);
      auto src = htonl(ssrc);
      memcpy(packet + 2, &s, 2);
      memcpy(packet + 4, &ts, 4);
      memcpy(packet + 8, &src, 4);
      int n = opus_encode_float(encoder, a.data() + p, 480, packet + 12, 1388);
      if (n <= 0 || rtcSendMessage(tr, (char *)packet, n + 12) < 0) {
        app.event("send_error");
        break;
      }
      if (turn.id != lastTurn || !app.speaking) {
        app.speaking = true;
        app.metric("stop_to_first_rtp_ms", turn.end);
        app.event("speaking");
        lastTurn = turn.id;
      }
      timestamp += 960;
      next += 20ms;
    }
  }
}
} // namespace
void startMedia() {
  rtcInitLogger(RTC_LOG_ERROR, nullptr);
  std::thread(decode).detach();
  std::thread(transmit).detach();
}
void stopPeer(std::string call) {
  std::lock_guard guard(session);
  {
    std::lock_guard lock(app.lock);
    if (call.empty() || app.call != call)
      return;
  }
  clear();
  app.event("closed");
}
Json offer(std::string sdp) {
  std::lock_guard guard(session);
  if (app.connected && ms(lastAudio.load()) < 4000)
    throw std::runtime_error("Already connected");
  std::smatch m;
  if (!std::regex_search(sdp, m, std::regex("a=rtpmap:([0-9]{1,3}) opus/48000/2", std::regex::icase)))
    throw std::runtime_error("Opus required");
  int pt = std::stoi(m[1]);
  if (pt < 96 || pt > 127)
    throw std::runtime_error("Bad payload type");
  if (!std::regex_search(sdp, m, std::regex("a=mid:([A-Za-z0-9_-]+)")))
    throw std::runtime_error("Missing MID");
  std::string mid = m[1];
  clear();
  payload = pt;
  gathered = -1;
  rtcConfiguration config{};
  config.disableAutoNegotiation = true;
  int pc = app.pc = rtcCreatePeerConnection(&config);
  try {
    rtcSetStateChangeCallback(pc, [](int id, rtcState state, void *) {
      if (id != app.pc)
        return;
      if (state == RTC_CONNECTED) {
        lastAudio = Clock::now();
        app.connected = true;
        app.event("connected");
      } else if (state >= RTC_DISCONNECTED) {
        app.connected = false;
        app.interrupt();
        app.event("closed");
      }
    });
    rtcSetGatheringStateChangeCallback(pc, [](int id, rtcGatheringState state, void *) {
      if (state == RTC_GATHERING_COMPLETE)
        gathered = id;
    });
    rtcTrackInit audio{
        RTC_DIRECTION_SENDRECV, RTC_CODEC_OPUS, pt, ssrc, mid.c_str(), "assistant-hub", "assistant-hub", "mic", nullptr};
    int tr = app.track = rtcAddTrackEx(pc, &audio);
    if (tr < 0 || rtcSetMessageCallback(tr, incoming) < 0 ||
        rtcSetRemoteDescription(pc, sdp.c_str(), "offer") < 0 ||
        rtcSetLocalDescription(pc, "answer") < 0)
      throw std::runtime_error("WebRTC negotiation failed");
    for (int i = 0; i < 500 && gathered != pc; i++)
      std::this_thread::sleep_for(10ms);
    char desc[32768]{};
    if (gathered != pc || rtcGetLocalDescription(pc, desc, sizeof desc) < 0)
      throw std::runtime_error("ICE timeout");
    std::lock_guard lock(app.lock);
    app.call = std::to_string(pc);
    return {{"type", "answer"}, {"sdp", desc}, {"callID", app.call}};
  } catch (...) {
    clear();
    throw;
  }
}
