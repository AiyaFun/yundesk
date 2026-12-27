// The parts of NativeSession that clipboard sync needs. The real ones are in
// native/rtc_bridge.cpp, which cannot be built for a computer.
#include <jni.h>

#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>

#include "clipsync/clip_p2p.h"
#include "mobile_device_trust.h"

using crossdesk::mobile_controller::DeviceTrustIdentity;

extern "C" JNIEXPORT jstring JNICALL
Java_cn_crossdesk_mobile_NativeSession_nGenerateTrustKey(JNIEnv* env, jclass) {
  return env->NewStringUTF(DeviceTrustIdentity::GeneratePrivateKey().c_str());
}
extern "C" JNIEXPORT jstring JNICALL Java_cn_crossdesk_mobile_NativeSession_nTrustInfo(
    JNIEnv* env, jclass, jstring key, jstring device) {
  const auto text = [&](jstring value) {
    const char* bytes = env->GetStringUTFChars(value, nullptr);
    std::string result(bytes);
    env->ReleaseStringUTFChars(value, bytes);
    return result;
  };
  const DeviceTrustIdentity identity(text(key));
  return env->NewStringUTF(nlohmann::json{{"pairing", identity.PairingInfo(text(device), "Android")},
                                          {"fingerprint", identity.Fingerprint()}}
                               .dump()
                               .c_str());
}

// The account that may use the official relay as far as the tests go.
std::string HostAccount() { return "someone@example.com"; }

// Signaling servers in memory. Those that are called "refused" let nobody in,
// the others let everybody in and have no other devices.
crossdesk::clipsync::SignalPeerFactory HostPeers(const std::string& server) {
  using crossdesk::clipsync::SignalPeer;
  struct Station : SignalPeer {
    Events events;
    explicit Station(Events e) : events(std::move(e)) {}
    bool Join(const std::string& target) override {
      events.ended(target.substr(0, target.find('@')), End::Away, 0);
      return true;
    }
    bool Send(const std::string&, Lane, std::string_view) override { return false; }
    void Disconnect(const std::string&) override {}
    void Watch(const std::vector<std::string>& ids) override {
      for (const auto& id : ids) events.presence(id, false);
    }
  };
  const bool refuses = server.compare(0, 7, "refused") == 0;
  return [refuses](SignalPeer::Config config, SignalPeer::Events events) -> std::unique_ptr<SignalPeer> {
    auto station = std::make_unique<Station>(std::move(events));
    if (refuses) station->events.signed_out(SignalPeer::SignOut::Refused);
    else station->events.signed_in(config.login);
    return station;
  };
}
