#include "public_account_client.h"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <memory>
#include <random>
#include <sstream>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif

#include "../gui/assets/localization/localization.h"
#include "rd_log.h"

namespace crossdesk {

namespace {
using localization::Tr;

std::string Trim(const std::string& raw) {
  size_t start = 0;
  while (start < raw.size() &&
         std::isspace(static_cast<unsigned char>(raw[start]))) {
    ++start;
  }
  size_t end = raw.size();
  while (end > start &&
         std::isspace(static_cast<unsigned char>(raw[end - 1]))) {
    --end;
  }
  return raw.substr(start, end - start);
}

std::string ToLowerAscii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return s;
}

std::string DigitsOnly(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char c : raw) {
    if (std::isdigit(c)) out.push_back(static_cast<char>(c));
  }
  return out;
}

struct ClassifiedAccount {
  enum class Kind { kInvalid, kEmail, kPhone };
  Kind kind = Kind::kInvalid;
  std::string normalized;
};

ClassifiedAccount ClassifyAccountInput(const std::string& raw) {
  const std::string trimmed = Trim(raw);
  if (trimmed.empty()) return {};
  if (trimmed.find('@') != std::string::npos) {
    const std::string lower = ToLowerAscii(trimmed);
    const auto at = lower.find('@');
    const auto dot = lower.rfind('.');
    if (at > 0 && dot != std::string::npos && dot > at + 1 &&
        dot + 1 < lower.size()) {
      return {ClassifiedAccount::Kind::kEmail, lower};
    }
    return {};
  }
  bool has_plus = !trimmed.empty() && trimmed[0] == '+';
  std::string digits;
  for (size_t i = has_plus ? 1 : 0; i < trimmed.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(trimmed[i]);
    if (std::isdigit(c)) {
      digits.push_back(static_cast<char>(c));
    } else if (c == ' ' || c == '-') {
      continue;
    } else {
      return {};
    }
  }
  if (has_plus) {
    if (digits.size() >= 7 && digits.size() <= 15) {
      if (digits.size() == 13 && digits.rfind("861", 0) == 0) {
        return {ClassifiedAccount::Kind::kPhone, digits.substr(2)};
      }
      return {ClassifiedAccount::Kind::kPhone, "+" + digits};
    }
    return {};
  }
  if (digits.size() == 11 && digits[0] == '1') {
    return {ClassifiedAccount::Kind::kPhone, digits};
  }
  return {};
}

std::string DesktopPlatformKey() {
#if defined(__APPLE__)
  return "macos";
#elif defined(_WIN32)
  return "windows";
#else
  return "linux";
#endif
}

std::string LangHeaderFor(const std::string& lang_code) {
  const std::string low = ToLowerAscii(lang_code);
  if (low.empty() || low.rfind("zh", 0) == 0) return "zh";
  return "en";
}

// Portable FIPS 180-4 SHA-256 for OAuth2 PKCE S256
std::array<std::uint8_t, 32> Sha256Bytes(const std::string& input) {
  static constexpr std::uint32_t kK[64] = {
      0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
      0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
      0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
      0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
      0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
      0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
      0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
      0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
      0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
      0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
      0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
      0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
      0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

  auto rotr = [](std::uint32_t x, std::uint32_t n) -> std::uint32_t {
    return (x >> n) | (x << (32u - n));
  };

  std::uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

  std::vector<std::uint8_t> msg(input.begin(), input.end());
  const std::uint64_t bit_len = static_cast<std::uint64_t>(msg.size()) * 8u;
  msg.push_back(0x80u);
  while ((msg.size() % 64u) != 56u) {
    msg.push_back(0x00u);
  }
  for (int i = 7; i >= 0; --i) {
    msg.push_back(static_cast<std::uint8_t>((bit_len >> (i * 8)) & 0xffu));
  }

  for (size_t chunk = 0; chunk < msg.size(); chunk += 64u) {
    std::uint32_t w[64]{};
    for (int i = 0; i < 16; ++i) {
      const size_t j = chunk + static_cast<size_t>(i) * 4u;
      w[i] = (static_cast<std::uint32_t>(msg[j]) << 24u) |
             (static_cast<std::uint32_t>(msg[j + 1]) << 16u) |
             (static_cast<std::uint32_t>(msg[j + 2]) << 8u) |
             static_cast<std::uint32_t>(msg[j + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const std::uint32_t s0 =
          rotr(w[i - 15], 7u) ^ rotr(w[i - 15], 18u) ^ (w[i - 15] >> 3u);
      const std::uint32_t s1 =
          rotr(w[i - 2], 17u) ^ rotr(w[i - 2], 19u) ^ (w[i - 2] >> 10u);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      const std::uint32_t S1 = rotr(e, 6u) ^ rotr(e, 11u) ^ rotr(e, 25u);
      const std::uint32_t ch = (e & f) ^ ((~e) & g);
      const std::uint32_t temp1 = hh + S1 + ch + kK[i] + w[i];
      const std::uint32_t S0 = rotr(a, 2u) ^ rotr(a, 13u) ^ rotr(a, 22u);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t temp2 = S0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + temp1;
      d = c;
      c = b;
      b = a;
      a = temp1 + temp2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }

  std::array<std::uint8_t, 32> out{};
  for (int i = 0; i < 8; ++i) {
    out[i * 4] = static_cast<std::uint8_t>((h[i] >> 24u) & 0xffu);
    out[i * 4 + 1] = static_cast<std::uint8_t>((h[i] >> 16u) & 0xffu);
    out[i * 4 + 2] = static_cast<std::uint8_t>((h[i] >> 8u) & 0xffu);
    out[i * 4 + 3] = static_cast<std::uint8_t>(h[i] & 0xffu);
  }
  return out;
}

std::string Base64UrlEncode(const std::uint8_t* data, size_t len) {
  static constexpr char kTable[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::string out;
  out.reserve((len * 4 + 2) / 3);
  for (size_t i = 0; i < len; i += 3) {
    const std::uint32_t b0 = data[i];
    const std::uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0u;
    const std::uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0u;
    const std::uint32_t triple = (b0 << 16u) | (b1 << 8u) | b2;
    out.push_back(kTable[(triple >> 18u) & 0x3fu]);
    out.push_back(kTable[(triple >> 12u) & 0x3fu]);
    if (i + 1 < len) out.push_back(kTable[(triple >> 6u) & 0x3fu]);
    if (i + 2 < len) out.push_back(kTable[triple & 0x3fu]);
  }
  return out;
}

std::vector<std::uint8_t> RandomBytes(size_t n) {
  std::random_device rd;
  std::vector<std::uint8_t> buf(n);
  for (size_t i = 0; i < n; ++i) {
    buf[i] = static_cast<std::uint8_t>(rd() & 0xffu);
  }
  return buf;
}

std::string RandomHex(size_t num_bytes) {
  static constexpr char kHex[] = "0123456789abcdef";
  const auto bytes = RandomBytes(num_bytes);
  std::string out;
  out.reserve(num_bytes * 2);
  for (std::uint8_t b : bytes) {
    out.push_back(kHex[(b >> 4u) & 0x0fu]);
    out.push_back(kHex[b & 0x0fu]);
  }
  return out;
}

std::string UrlEncode(const std::string& s) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(s.size() * 2);
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4u) & 0x0fu]);
      out.push_back(kHex[c & 0x0fu]);
    }
  }
  return out;
}

std::filesystem::path GetSharedSsoFilePath() {
#ifdef _WIN32
  const char* home = std::getenv("USERPROFILE");
#else
  const char* home = std::getenv("HOME");
#endif
  if (!home || !*home) return {};
  return std::filesystem::path(home) / ".iyunci" / "sso.json";
}

#ifdef __APPLE__
std::string ReadMacKeychainItem(CFStringRef service, CFStringRef access_group) {
  CFMutableDictionaryRef query = CFDictionaryCreateMutable(
      kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks);
  CFDictionarySetValue(query, kSecClass, kSecClassGenericPassword);
  CFDictionarySetValue(query, kSecAttrService, service);
  if (access_group) {
    CFDictionarySetValue(query, kSecAttrAccessGroup, access_group);
  }
  CFDictionarySetValue(query, kSecReturnData, kCFBooleanTrue);
  CFDictionarySetValue(query, kSecMatchLimit, kSecMatchLimitOne);

  CFTypeRef result = nullptr;
  const OSStatus st = SecItemCopyMatching(query, &result);
  CFRelease(query);
  if (st != errSecSuccess || !result) return {};

  std::string out;
  if (CFGetTypeID(result) == CFDataGetTypeID()) {
    CFDataRef data = static_cast<CFDataRef>(result);
    const CFIndex len = CFDataGetLength(data);
    const UInt8* ptr = CFDataGetBytePtr(data);
    if (ptr && len > 0) {
      out.assign(reinterpret_cast<const char*>(ptr), static_cast<size_t>(len));
    }
  }
  CFRelease(result);
  return Trim(out);
}

void WriteMacKeychainItem(const std::string& token) {
  if (token.empty()) return;
  CFDataRef data = CFDataCreate(
      kCFAllocatorDefault, reinterpret_cast<const UInt8*>(token.data()),
      static_cast<CFIndex>(token.size()));
  if (!data) return;

  auto try_write = [&](CFStringRef group) -> bool {
    CFMutableDictionaryRef del_q = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(del_q, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(del_q, kSecAttrService, CFSTR("cn.iyunci.account.sso"));
    if (group) CFDictionarySetValue(del_q, kSecAttrAccessGroup, group);
    SecItemDelete(del_q);
    CFRelease(del_q);

    CFMutableDictionaryRef add_q = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(add_q, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(add_q, kSecAttrService, CFSTR("cn.iyunci.account.sso"));
    if (group) CFDictionarySetValue(add_q, kSecAttrAccessGroup, group);
    CFDictionarySetValue(add_q, kSecAttrAccessible,
                         kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly);
    CFDictionarySetValue(add_q, kSecValueData, data);
    const OSStatus st = SecItemAdd(add_q, nullptr);
    CFRelease(add_q);
    return st == errSecSuccess;
  };

  if (!try_write(CFSTR("8639VLTT9H.cn.iyunci.shared"))) {
    (void)try_write(nullptr);
  }
  CFRelease(data);
}
#endif

std::vector<std::string> ReadLocalSsoCandidates() {
  std::vector<std::string> out;
  auto push_unique = [&](const std::string& t) {
    if (t.size() < 20) return;
    if (std::find(out.begin(), out.end(), t) == out.end()) {
      out.push_back(t);
    }
  };
#ifdef __APPLE__
  push_unique(ReadMacKeychainItem(CFSTR("cn.iyunci.account.sso"),
                                  CFSTR("8639VLTT9H.cn.iyunci.shared")));
  push_unique(ReadMacKeychainItem(CFSTR("cn.iyunci.account.sso"), nullptr));
#endif
  const auto p = GetSharedSsoFilePath();
  std::error_code ec;
  if (!p.empty() && std::filesystem::exists(p, ec)) {
    std::ifstream in(p, std::ios::binary);
    if (in) {
      try {
        const auto j = nlohmann::json::parse(in);
        push_unique(Trim(j.value("device_sso_token", "")));
      } catch (...) {
      }
    }
  }
  return out;
}

void WriteLocalSsoToken(const std::string& token) {
  if (token.size() < 20) return;
#ifdef __APPLE__
  WriteMacKeychainItem(token);
#endif
  const auto p = GetSharedSsoFilePath();
  if (p.empty()) return;
  std::error_code ec;
  if (p.has_parent_path()) {
    std::filesystem::create_directories(p.parent_path(), ec);
  }
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  if (!out) return;
  out << nlohmann::json{{"device_sso_token", token}}.dump();
  out.close();
#ifndef _WIN32
  std::filesystem::permissions(
      p,
      std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
      std::filesystem::perm_options::replace, ec);
#endif
}

std::string JsonStr(const nlohmann::json& obj, const char* key) {
  if (!obj.is_object()) return {};
  const auto it = obj.find(key);
  if (it == obj.end() || !it->is_string()) return {};
  return Trim(it->get<std::string>());
}

// Unlike the label, never something that users choose for themselves.
std::string ExtractVerifiedEmail(const nlohmann::json& user_obj) {
  if (!user_obj.is_object()) return {};
  const auto identities = user_obj.find("identities");
  if (identities == user_obj.end() || !identities->is_array()) return {};
  for (const auto& item : *identities)
    if (JsonStr(item, "provider") == "email") {
      const std::string address = JsonStr(item, "display");
      if (address.find('@') != std::string::npos && address.find('*') == std::string::npos)
        return address;
    }
  return {};
}

std::string ExtractUserDisplayLabel(const nlohmann::json& user_obj,
                                    const std::string& fallback) {
  if (user_obj.is_object()) {
    const std::string pm = JsonStr(user_obj, "phone_masked");
    if (!pm.empty() && fallback.find('@') == std::string::npos) return pm;

    const auto id_it = user_obj.find("identities");
    if (id_it != user_obj.end() && id_it->is_array()) {
      const bool prefer_email = fallback.find('@') != std::string::npos;
      std::string phone_disp;
      std::string email_disp;
      std::string any_disp;
      for (const auto& item : *id_it) {
        const std::string prov = JsonStr(item, "provider");
        const std::string disp = JsonStr(item, "display");
        if (disp.empty()) continue;
        if (any_disp.empty()) any_disp = disp;
        if (prov == "phone" && phone_disp.empty()) phone_disp = disp;
        if (prov == "email" && email_disp.empty()) email_disp = disp;
      }
      if (prefer_email && !email_disp.empty()) return email_disp;
      if (!phone_disp.empty()) return phone_disp;
      if (!email_disp.empty()) return email_disp;
      if (!any_disp.empty() && fallback.empty()) return any_disp;
    }
    if (!fallback.empty()) return fallback;
    const std::string nick = JsonStr(user_obj, "nickname");
    if (!nick.empty()) return nick;
    if (!pm.empty()) return pm;
    const std::string uid = JsonStr(user_obj, "uid");
    if (!uid.empty()) return "UID:" + uid.substr(0, 8);
  }
  return fallback.empty() ? std::string("云磁统一账户") : fallback;
}

#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
void ConfigurePublicAuthLinuxCa(httplib::Client* cli) {
  namespace fs = std::filesystem;
  if (const char* env_file = std::getenv("SSL_CERT_FILE")) {
    std::error_code ec;
    if (*env_file && fs::exists(env_file, ec)) {
      cli->set_ca_cert_path(env_file);
      return;
    }
  }
  for (const char* p : {
           "/etc/ssl/certs/ca-certificates.crt",
           "/etc/pki/tls/certs/ca-bundle.crt",
           "/etc/ssl/ca-bundle.pem",
           "/etc/pki/tls/cacert.pem",
           "/etc/ssl/cert.pem",
           "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
       }) {
    std::error_code ec;
    if (fs::exists(p, ec)) {
      cli->set_ca_cert_path(p);
      return;
    }
  }
}
#endif

void PrepareHttpsClient(httplib::Client& cli, int timeout_sec = 15) {
  cli.set_connection_timeout(10);
  cli.set_read_timeout(timeout_sec);
  cli.set_write_timeout(10);
  cli.set_follow_location(true);
#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
  ConfigurePublicAuthLinuxCa(&cli);
#elif defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__APPLE__)
  std::error_code ec;
  if (std::filesystem::exists("/etc/ssl/cert.pem", ec)) {
    cli.set_ca_cert_path("/etc/ssl/cert.pem");
  }
#endif
}

// Reuse httplib::Client instances per origin so OpenSSL parses the system CA
// certificate store only once per pooled client (via SSLClient::initialize_cert_)
// instead of re-parsing /etc/ssl/cert.pem on every background device poll.
class PooledHttpsClient {
 public:
  PooledHttpsClient(const std::string& origin, int timeout_sec = 15)
      : origin_(origin) {
    {
      std::lock_guard<std::mutex> lock(PoolMutex());
      auto& bucket = Pool()[origin_];
      if (!bucket.empty()) {
        client_ = std::move(bucket.back());
        bucket.pop_back();
      }
    }
    if (!client_) {
      client_ = std::make_unique<httplib::Client>(origin_);
      PrepareHttpsClient(*client_, timeout_sec);
    } else {
      client_->set_read_timeout(timeout_sec);
    }
  }

  ~PooledHttpsClient() {
    if (!client_) return;
    std::lock_guard<std::mutex> lock(PoolMutex());
    auto& bucket = Pool()[origin_];
    if (bucket.size() < 4) {
      bucket.push_back(std::move(client_));
    }
  }

  PooledHttpsClient(const PooledHttpsClient&) = delete;
  PooledHttpsClient& operator=(const PooledHttpsClient&) = delete;

  httplib::Client& operator*() { return *client_; }
  httplib::Client* operator->() { return client_.get(); }

 private:
  static std::mutex& PoolMutex() {
    static auto* m = new std::mutex();
    return *m;
  }
  static std::unordered_map<std::string,
                            std::vector<std::unique_ptr<httplib::Client>>>&
  Pool() {
    static auto* p = new std::unordered_map<
        std::string, std::vector<std::unique_ptr<httplib::Client>>>();
    return *p;
  }

  std::string origin_;
  std::unique_ptr<httplib::Client> client_;
};

std::int64_t NowEpochSec() {
  return static_cast<std::int64_t>(std::time(nullptr));
}

void AuthorizePublicNodeIp(const std::string& access_token,
                           const std::string& account_label,
                           const std::string& device_name) {
  if (access_token.empty()) return;
  PooledHttpsClient pub_cli_guard(kOfficialPublicHttpsOrigin, 10);
  auto& pub_cli = *pub_cli_guard;
  httplib::Headers hb_headers = {
      {"Authorization", "Bearer " + access_token},
      {"X-Account-Label", account_label},
      {"X-Device-Name", device_name.empty() ? "YunDesk Desktop" : device_name},
  };
  const nlohmann::json hb_body{{"account", account_label}};
  (void)pub_cli.Post("/api/auth/heartbeat", hb_headers, hb_body.dump(),
                     "application/json");
}

}  // namespace

PublicAccountClient::PublicAccountClient(std::filesystem::path storage_file)
    : storage_file_(std::move(storage_file)) {
  LoadFromDisk();
}

PublicAccountClient::~PublicAccountClient() {
  stopping_.store(true);
  CancelBrowserOAuth();
  {
    std::string tok;
    std::string dev_key;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      tok = token_;
      dev_key = device_id_;
    }
    if (!tok.empty() && !dev_key.empty()) {
      try {
        PooledHttpsClient cli_guard(kOfficialPublicHttpsOrigin, 2);
        auto& cli = *cli_guard;
        httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
        const nlohmann::json body{{"device_key", dev_key}};
        (void)cli.Post("/api/auth/devices/offline", headers, body.dump(),
                       "application/json");
      } catch (...) {
      }
    }
  }
  if (worker_.joinable()) worker_.join();
  if (heartbeat_worker_.joinable()) heartbeat_worker_.join();
  if (sso_worker_.joinable()) sso_worker_.join();
  if (devices_worker_.joinable()) devices_worker_.join();
  if (report_worker_.joinable()) report_worker_.join();
  if (saved_report_worker_.joinable()) saved_report_worker_.join();
  if (pass_worker_.joinable()) pass_worker_.join();
}

void PublicAccountClient::LoadFromDisk() {
  std::string generated_dev_id;
  std::error_code ec;
  if (std::filesystem::exists(storage_file_, ec)) {
    std::ifstream in(storage_file_, std::ios::binary);
    if (in) {
      try {
        const auto j = nlohmann::json::parse(in);
        std::lock_guard<std::mutex> lock(mutex_);
        uid_ = JsonStr(j, "uid");
        email_ = JsonStr(j, "email");
        verified_known_ = j.contains("verified_email");
        verified_email_ = JsonStr(j, "verified_email");
        token_ = JsonStr(j, "token");
        refresh_token_ = JsonStr(j, "refresh_token");
        if (j.contains("expires_at") && j["expires_at"].is_number_integer()) {
          expires_at_ = j["expires_at"].get<std::int64_t>();
        }
        device_id_ = JsonStr(j, "device_id");
        if (device_id_.size() < 16) {
          device_id_ = "yd-" + RandomHex(16);
          SaveToDiskLocked();
        }
        return;
      } catch (const std::exception& e) {
        LOG_WARN("Failed to load public_account.json: {}", e.what());
      }
    }
  }
  std::lock_guard<std::mutex> lock(mutex_);
  device_id_ = "yd-" + RandomHex(16);
  SaveToDiskLocked();
}

void PublicAccountClient::SaveToDiskLocked() {
  std::error_code ec;
  if (storage_file_.has_parent_path()) {
    std::filesystem::create_directories(storage_file_.parent_path(), ec);
  }
  if (device_id_.size() < 16) {
    device_id_ = "yd-" + RandomHex(16);
  }
  const auto tmp = storage_file_.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return;
    nlohmann::json j{
        {"uid", uid_},
        {"email", email_},
        {"token", token_},
        {"refresh_token", refresh_token_},
        {"expires_at", expires_at_},
        {"device_id", device_id_},
    };
    if (verified_known_) j["verified_email"] = verified_email_;
    out << j.dump();
  }
#ifndef _WIN32
  std::filesystem::permissions(
      tmp,
      std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
      std::filesystem::perm_options::replace, ec);
#endif
  std::filesystem::rename(tmp, storage_file_, ec);
  if (ec) {
    std::filesystem::copy_file(
        tmp, storage_file_, std::filesystem::copy_options::overwrite_existing,
        ec);
    std::filesystem::remove(tmp, ec);
  }
}

void PublicAccountClient::ClearSessionLocked() {
  uid_.clear();
  email_.clear();
  verified_email_.clear();
  verified_known_ = false;
  next_verification_ = {};
  token_.clear();
  refresh_token_.clear();
  expires_at_ = 0;
  cloud_devices_.clear();
  clip_entries_.reset();
  ++clip_revision_;
  SaveToDiskLocked();
}

bool PublicAccountClient::IsSignedIn() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return !email_.empty() && (!token_.empty() || !refresh_token_.empty());
}

std::string PublicAccountClient::SignedInEmail() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return email_;
}

std::string PublicAccountClient::VerifiedEmail() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return token_.empty() && refresh_token_.empty() ? std::string{} : verified_email_;
}

std::string PublicAccountClient::SignedInUid() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return uid_;
}

bool PublicAccountClient::HasSsoCandidate() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return !sso_candidate_token_.empty() && !sso_candidate_label_.empty();
}

std::string PublicAccountClient::SsoCandidateLabel() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return sso_candidate_label_;
}

std::string PublicAccountClient::BuildManageAccountUrl() const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!token_.empty() && token_.rfind("eyJ", 0) == 0) {
    return std::string(kIyunciAccountIssuer) + "/account?token=" +
           UrlEncode(token_) + "&app_id=" + kIyunciAppId;
  }
  return std::string(kIyunciAccountIssuer) + "/account";
}

std::vector<PublicAccountClient::CloudDevice>
PublicAccountClient::CloudDevices() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return cloud_devices_;
}

PublicAccountClient::ParsedConnectTarget
PublicAccountClient::ParseConnectTarget(const std::string& raw) {
  ParsedConnectTarget out{};
  const std::string s = Trim(raw);
  if (s.empty()) return out;

  auto url_decode = [](const std::string& in) -> std::string {
    std::string res;
    res.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
      if (in[i] == '%' && i + 2 < in.size() &&
          std::isxdigit(static_cast<unsigned char>(in[i + 1])) &&
          std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
        const std::string hex = in.substr(i + 1, 2);
        res.push_back(static_cast<char>(std::strtol(hex.c_str(), nullptr, 16)));
        i += 2;
      } else if (in[i] == '+') {
        res.push_back(' ');
      } else {
        res.push_back(in[i]);
      }
    }
    return res;
  };

  auto valid_host = [](const std::string& h) -> bool {
    if (h.empty() || h.size() > 253 || h.front() == '.' || h.back() == '.') {
      return false;
    }
    for (unsigned char c : h) {
      if (!(std::isalnum(c) || c == '.' || c == '-')) return false;
    }
    return true;
  };

  // 1) yundesk://connect?host=xxx&port=9099&id=123456789
  const std::string low = ToLowerAscii(s);
  if (low.rfind("yundesk://", 0) == 0) {
    const auto qpos = s.find('?');
    if (qpos == std::string::npos) return out;
    std::string id_val, host_val, port_val;
    size_t pos = qpos + 1;
    while (pos <= s.size()) {
      const auto amp = s.find('&', pos);
      const std::string kv =
          (amp == std::string::npos) ? s.substr(pos) : s.substr(pos, amp - pos);
      const auto eq = kv.find('=');
      if (eq != std::string::npos) {
        const std::string k = ToLowerAscii(kv.substr(0, eq));
        const std::string v = Trim(url_decode(kv.substr(eq + 1)));
        if (k == "id" || k == "peer_id") id_val = v;
        else if (k == "host" || k == "server") host_val = v;
        else if (k == "port") port_val = v;
      }
      if (amp == std::string::npos) break;
      pos = amp + 1;
    }
    const std::string digits = DigitsOnly(id_val);
    if (digits.size() != 9 || !valid_host(host_val)) return out;
    int port = (ToLowerAscii(host_val) == kOfficialPublicSignalHost) ? 443 : 9099;
    if (!port_val.empty()) {
      try {
        port = std::stoi(port_val);
      } catch (...) {
        return out;
      }
    }
    if (port < 1 || port > 65535) return out;
    out.peer_id = digits;
    out.signal_host = host_val;
    out.signal_port = port;
    out.has_server_override = true;
    out.valid = true;
    return out;
  }

  // 2) Cross-server form: 727741598@host:port or 727 741 598@host
  const auto at = s.find('@');
  if (at != std::string::npos) {
    const std::string digits = DigitsOnly(s.substr(0, at));
    const std::string ep = Trim(s.substr(at + 1));
    if (digits.size() != 9 || ep.empty()) return out;
    std::string host = ep;
    int port = 0;
    const auto colon = ep.rfind(':');
    if (colon != std::string::npos) {
      host = Trim(ep.substr(0, colon));
      const std::string pstr = Trim(ep.substr(colon + 1));
      try {
        port = std::stoi(pstr);
      } catch (...) {
        return out;
      }
    } else {
      port = (ToLowerAscii(host) == kOfficialPublicSignalHost) ? 443 : 9099;
    }
    if (!valid_host(host) || port < 1 || port > 65535) return out;
    out.peer_id = digits;
    out.signal_host = host;
    out.signal_port = port;
    out.has_server_override = true;
    out.valid = true;
    return out;
  }

  // 3) Standard 9-digit peer ID
  const std::string digits = DigitsOnly(s);
  if (digits.size() == 9) {
    out.peer_id = digits;
    out.valid = true;
  }
  return out;
}

void PublicAccountClient::ReportDeviceAsync(const std::string& peer_id,
                                            const std::string& signal_host,
                                            int signal_port,
                                            const std::string& device_name,
                                            const std::string& mutual_token) {
  if (stopping_.load() || !IsSignedIn()) return;
  const std::string digits = DigitsOnly(peer_id);
  const std::string host = Trim(signal_host);
  if (digits.size() != 9 || host.empty() || signal_port < 1 ||
      signal_port > 65535) {
    return;
  }
  std::string dev_id, clip_key;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    dev_id = device_id_;
    clip_key = clip_identity_.public_key;
  }
  if (report_inflight_.exchange(true)) return;
  if (report_worker_.joinable()) report_worker_.join();
  if (saved_report_worker_.joinable()) saved_report_worker_.join();
  report_worker_ = std::thread([this, digits, host, signal_port, device_name, dev_id, mutual_token,
                                clip_key]() {
    if (!stopping_.load()) {
      std::string tok;
      if (RefreshAccessToken(&tok) && !tok.empty()) {
        PooledHttpsClient cli_guard(kOfficialPublicHttpsOrigin, 10);
        auto& cli = *cli_guard;
        httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
        nlohmann::json body{
            {"device_key", dev_id},
            {"peer_id", digits},
            {"signal_host", host},
            {"signal_port", signal_port},
            {"device_name", device_name.empty() ? "YunDesk Desktop" : device_name},
            {"platform", DesktopPlatformKey()},
            {"can_host", true},
            {"mutual_token", mutual_token},
        };
        if (!clip_key.empty()) body["identity_key"] = clip_key;
        const auto reg_res = cli.Post("/api/auth/devices/register", headers, body.dump(),
                                      "application/json");
        if (reg_res && reg_res->status == 200) refetch_devices_.store(true);
      }
    }
    report_inflight_.store(false);
  });
}

void PublicAccountClient::ReportSavedDevicesAsync(std::vector<CloudDevice> devices) {
  if (stopping_.load() || !IsSignedIn() || devices.empty()) return;
  std::vector<CloudDevice> to_send;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& d : devices) {
      std::string digits;
      for (unsigned char c : d.peer_id) {
        if (std::isdigit(c)) digits.push_back(static_cast<char>(c));
      }
      if (digits.size() != 9 || d.signal_host.empty()) continue;
      int p = (d.signal_port > 0 && d.signal_port <= 65535)
          ? d.signal_port
          : (d.signal_host == kOfficialPublicSignalHost ? 443 : 9099);
      const std::string key = "saved-" + digits + "@" + d.signal_host + ":" + std::to_string(p);
      bool already_in_cloud = false;
      for (const auto& existing : cloud_devices_) {
        if (existing.peer_id == digits && existing.signal_host == d.signal_host && existing.signal_port == p) {
          already_in_cloud = true;
          break;
        }
      }
      if (already_in_cloud) continue;
      if (synced_saved_device_keys_.insert(key).second) {
        d.device_key = key;
        d.peer_id = digits;
        d.signal_port = p;
        to_send.push_back(std::move(d));
      }
    }
  }
  if (to_send.empty()) return;
  if (saved_report_inflight_.exchange(true)) return;
  if (saved_report_worker_.joinable()) saved_report_worker_.join();
  saved_report_worker_ = std::thread([this, to_send = std::move(to_send)]() {
    if (!stopping_.load()) {
      std::string tok;
      if (RefreshAccessToken(&tok) && !tok.empty()) {
        PooledHttpsClient cli_guard(kOfficialPublicHttpsOrigin, 10);
        auto& cli = *cli_guard;
        httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
        for (const auto& d : to_send) {
          if (stopping_.load()) break;
          const nlohmann::json body{
              {"device_key", d.device_key},
              {"peer_id", d.peer_id},
              {"signal_host", d.signal_host},
              {"signal_port", d.signal_port},
              {"device_name", d.device_name.empty() ? d.peer_id : d.device_name},
              {"platform", d.platform.empty() ? "desktop" : d.platform},
              {"can_host", true},
          };
          (void)cli.Post("/api/auth/devices/register", headers, body.dump(),
                         "application/json");
        }
      }
    }
    saved_report_inflight_.store(false);
    refetch_devices_.store(true);
  });
}

std::string PublicAccountClient::LocalDeviceKey() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return device_id_;
}

void PublicAccountClient::FetchDevicesAsync() {
  if (stopping_.load() || !IsSignedIn()) return;
  if (devices_inflight_.exchange(true)) return;
  if (devices_worker_.joinable()) devices_worker_.join();

  devices_worker_ = std::thread([this]() {
    std::string tok;
    if (!RefreshAccessToken(&tok) || tok.empty()) {
      devices_inflight_.store(false);
      return;
    }
    PooledHttpsClient cli_guard(kOfficialPublicHttpsOrigin, 10);
    auto& cli = *cli_guard;
    httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
    const auto res = cli.Get("/api/auth/devices", headers);
    if (res && res->status == 200) {
      try {
        const auto j = nlohmann::json::parse(res->body);
        if (j.value("ok", false) && j.contains("devices") &&
            j["devices"].is_array()) {
          std::vector<ClipEntry> clip_entries;
          const auto decode_meeting = [](const std::string& token) -> std::string {
            if (token.size() <= 4 || token.compare(0, 4, "YDC-") != 0) return {};
            static constexpr const char* kB64 =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string out;
            int val = 0, valb = -8;
            for (size_t i = 4; i < token.size(); ++i) {
              const char c = token[i];
              if (c == '=') break;
              const char* p = std::strchr(kB64, c);
              if (!p) return {};
              val = (val << 6) + static_cast<int>(p - kB64);
              valb += 6;
              if (valb >= 0) {
                out.push_back(static_cast<char>((val >> valb) & 0xFF));
                valb -= 8;
              }
            }
            return out.size() <= 512 ? out : std::string{};
          };
          for (const auto& item : j["devices"])
            if (item.is_object())
              clip_entries.push_back({JsonStr(item, "device_key"), JsonStr(item, "identity_key"),
                                      JsonStr(item, "device_name"), JsonStr(item, "platform"),
                                      decode_meeting(JsonStr(item, "mutual_token"))});
          LearnVerifiedEmail(tok);
          KeepClipEntry(tok, clip_entries);
          {
            std::lock_guard<std::mutex> lock(mutex_);
            // Signed out while the request was running.
            if (!email_.empty()) {
              clip_entries_ = std::move(clip_entries);
              ++clip_revision_;
            }
          }
          std::vector<CloudDevice> list;
          std::unordered_map<std::string, std::size_t> dedup_idx;
          for (const auto& item : j["devices"]) {
            if (!item.is_object()) continue;
            CloudDevice d;
            d.device_key = JsonStr(item, "device_key");
            // Only there to carry a key, even if the service forgot `can_host`.
            if (d.device_key.rfind("clip1-", 0) == 0) continue;
            d.peer_id = DigitsOnly(JsonStr(item, "peer_id"));
            d.signal_host = JsonStr(item, "signal_host");
            d.signal_port = item.value("signal_port", 0);
            d.device_name = JsonStr(item, "device_name");
            d.platform = JsonStr(item, "platform");
            d.can_host = item.value("can_host", true);
            d.online = item.value("online", false);
            d.mutual_token = JsonStr(item, "mutual_token");
            if (item.contains("last_seen_at") &&
                item["last_seen_at"].is_number_integer()) {
              d.last_seen_at = item["last_seen_at"].get<std::int64_t>();
            }
            if (d.peer_id.size() == 9 && !d.signal_host.empty() &&
                d.signal_port > 0) {
              const bool is_saved = d.device_key.rfind("saved-", 0) == 0;
              if (is_saved) {
                d.online = false;
              } else if (d.last_seen_at > 0) {
                const std::int64_t seen_sec =
                    d.last_seen_at > 1000000000000LL ? (d.last_seen_at / 1000)
                                                     : d.last_seen_at;
                if (NowEpochSec() - seen_sec > 55) {
                  d.online = false;
                }
              }
              std::string host_lower = d.signal_host;
              for (auto& ch : host_lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
              const std::string ep = d.peer_id + "@" + host_lower + ":" + std::to_string(d.signal_port);
              auto it = dedup_idx.find(ep);
              if (it == dedup_idx.end()) {
                dedup_idx.emplace(ep, list.size());
                list.push_back(std::move(d));
              } else {
                const auto& prev = list[it->second];
                const bool prev_saved = prev.device_key.rfind("saved-", 0) == 0;
                if ((prev_saved && !is_saved) || (prev_saved == is_saved && d.online && !prev.online)) {
                  list[it->second] = std::move(d);
                }
              }
            }
          }
          // Drop stale "saved-" ghost entries when a real self-reported device with the same name exists,
          // and deduplicate offline legacy "android-<peerId>" entries when a newer/online Android card
          // with the same device_name exists (e.g. after switching servers).
          std::unordered_set<std::string> real_names;
          std::unordered_map<std::string, std::size_t> best_android_by_name;
          for (std::size_t i = 0; i < list.size(); ++i) {
            const auto& d = list[i];
            if (d.device_key.rfind("saved-", 0) != 0 && !d.device_name.empty()) {
              std::string nl = d.device_name;
              for (auto& ch : nl) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
              real_names.insert(nl);
              if (d.platform == "android") {
                auto it = best_android_by_name.find(nl);
                if (it == best_android_by_name.end()) {
                  best_android_by_name.emplace(nl, i);
                } else {
                  const auto& cur_best = list[it->second];
                  if ((d.online && !cur_best.online) ||
                      (d.online == cur_best.online && d.last_seen_at > cur_best.last_seen_at)) {
                    it->second = i;
                  }
                }
              }
            }
          }
          std::vector<CloudDevice> filtered;
          filtered.reserve(list.size());
          for (std::size_t i = 0; i < list.size(); ++i) {
            const auto& d = list[i];
            if (!d.device_name.empty()) {
              std::string nl = d.device_name;
              for (auto& ch : nl) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
              if (d.device_key.rfind("saved-", 0) == 0 && real_names.count(nl) > 0) {
                continue;
              }
              if (d.platform == "android" && d.device_key.rfind("saved-", 0) != 0) {
                auto it = best_android_by_name.find(nl);
                if (it != best_android_by_name.end() && it->second != i && !d.online) {
                  continue;
                }
              }
            }
            filtered.push_back(std::move(list[i]));
          }
          list = std::move(filtered);
          std::lock_guard<std::mutex> lock(mutex_);
          cloud_devices_ = std::move(list);
          devices_dirty_.store(true);
          if (pending_event_.kind == EventKind::kIdle) {
            pending_event_ = {EventKind::kDevicesUpdated, {}, {}, {}};
          }
        }
      } catch (...) {
      }
    }
    devices_inflight_.store(false);
  });
}

void PublicAccountClient::SetClipIdentity(ClipIdentity identity) {
  bool fetch = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (identity.public_key == clip_identity_.public_key &&
        identity.device_name == clip_identity_.device_name &&
        identity.meeting == clip_identity_.meeting)
      return;
    fetch = !identity.public_key.empty() && identity.meeting != clip_identity_.meeting &&
            !identity.meeting.empty();
    if (identity.public_key.empty()) old_clip_entry_ = clip_identity_.entry_key;
    else old_clip_entry_.clear();
    clip_identity_ = std::move(identity);
    clip_missing_ = 0;
    next_clip_entry_ = {};
  }
  if (fetch) refetch_devices_.store(true);
}

std::optional<std::vector<PublicAccountClient::ClipEntry>> PublicAccountClient::ClipEntries(
    uint64_t* revision) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (revision) *revision = clip_revision_;
  return clip_entries_;
}

void PublicAccountClient::LearnVerifiedEmail(const std::string& access_token) {
  std::string uid;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = std::chrono::steady_clock::now();
    if (verified_known_ || email_.empty() || now < next_verification_) return;
    next_verification_ = now + std::chrono::minutes(10);
    uid = uid_;
  }
  PooledHttpsClient cli_guard(kIyunciAccountIssuer, 10);
  auto& cli = *cli_guard;
  const auto res = cli.Get("/v1/me", httplib::Headers{{"Authorization", "Bearer " + access_token}});
  if (!res || res->status != 200) return;
  const auto answer = nlohmann::json::parse(res->body, nullptr, false);
  if (!answer.is_object() || !answer.contains("data") || !answer["data"].is_object()) return;
  std::lock_guard<std::mutex> lock(mutex_);
  // Somebody else may have signed in meanwhile.
  if (email_.empty() || uid != uid_ || uid.empty() || JsonStr(answer["data"], "uid") != uid) return;
  verified_email_ = ExtractVerifiedEmail(answer["data"]);
  verified_known_ = true;
  SaveToDiskLocked();
}

void PublicAccountClient::KeepClipEntry(const std::string& access_token,
                                        const std::vector<ClipEntry>& entries) {
  ClipIdentity identity;
  std::string remove;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    identity = clip_identity_;
    remove = std::exchange(old_clip_entry_, {});
    const bool listed = !identity.public_key.empty() &&
        std::any_of(entries.begin(), entries.end(), [&](const ClipEntry& entry) {
          return (entry.identity_key == identity.public_key ||
                  entry.device_key == identity.entry_key) &&
                 (identity.meeting.empty() || entry.meeting == identity.meeting);
        });
    const auto now = std::chrono::steady_clock::now();
    // If our meeting address just became ready, publish it immediately; otherwise
    // wait for a second list because the usual report may still be in flight.
    const bool meeting_update = !identity.public_key.empty() && !identity.meeting.empty() && !listed;
    clip_missing_ = listed || identity.public_key.empty() ? 0 : clip_missing_ + 1;
    if ((!meeting_update && clip_missing_ < 2) || now < next_clip_entry_) identity = {};
    else next_clip_entry_ = now + std::chrono::minutes(5);
    if (std::none_of(entries.begin(), entries.end(),
                     [&](const ClipEntry& entry) { return entry.device_key == remove; }))
      remove.clear();
  }
  if (identity.public_key.empty() && remove.empty()) return;
  PooledHttpsClient cli_guard(kOfficialPublicHttpsOrigin, 10);
  auto& cli = *cli_guard;
  const httplib::Headers headers = {{"Authorization", "Bearer " + access_token}};
  if (!remove.empty())
    (void)cli.Post("/api/auth/devices/remove", headers,
                   nlohmann::json{{"device_key", remove}}.dump(), "application/json");
  if (identity.public_key.empty()) return;
  const auto encode_meeting = [](const std::string& raw) -> std::string {
    if (raw.empty()) return {};
    static constexpr const char* kB64 =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out = "YDC-";
    int val = 0, valb = -6;
    for (unsigned char c : raw) {
      val = (val << 8) + c;
      valb += 8;
      while (valb >= 0) {
        out.push_back(kB64[(val >> valb) & 0x3F]);
        valb -= 6;
      }
    }
    if (valb > -6) out.push_back(kB64[((val << 8) >> (valb + 8)) & 0x3F]);
    while ((out.size() - 4) % 4) out.push_back('=');
    return out;
  };
  nlohmann::json reg_body{{"device_key", identity.entry_key},
                          {"identity_key", identity.public_key},
                          {"peer_id", "000000000"},
                          {"signal_host", identity.entry_host},
                          {"signal_port", 9099},
                          {"device_name", identity.device_name},
                          {"platform", "clip"},
                          {"can_host", false}};
  if (!identity.meeting.empty()) reg_body["mutual_token"] = encode_meeting(identity.meeting);
  const auto res = cli.Post(
                 "/api/auth/devices/register", headers, reg_body.dump(),
                 "application/json");
  // Only the status: the answer may repeat what belongs to the account.
  if (!res || res->status / 100 != 2)
    LOG_WARN("The account service did not take the clipboard entry: {}", res ? res->status : 0);
}

void PublicAccountClient::ReportDeviceOfflineAsync(const std::string& device_key) {
  if (stopping_.load() || !IsSignedIn() || device_key.empty()) return;
  std::thread([this, device_key]() {
    if (stopping_.load()) return;
    std::string tok;
    if (RefreshAccessToken(&tok) && !tok.empty() && !stopping_.load()) {
      try {
        PooledHttpsClient cli_guard(kOfficialPublicHttpsOrigin, 5);
        auto& cli = *cli_guard;
        httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
        const nlohmann::json body{{"device_key", device_key}};
        (void)cli.Post("/api/auth/devices/offline", headers, body.dump(),
                       "application/json");
      } catch (...) {
      }
    }
  }).detach();
}

void PublicAccountClient::ReportDeviceOfflineSync(const std::string& device_key) {
  if (device_key.empty() || !IsSignedIn()) return;
  std::string tok;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    tok = token_;
  }
  if (tok.empty()) {
    if (!RefreshAccessToken(&tok) || tok.empty()) return;
  }
  try {
    PooledHttpsClient cli_guard(kOfficialPublicHttpsOrigin, 2);
    auto& cli = *cli_guard;
    httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
    const nlohmann::json body{{"device_key", device_key}};
    (void)cli.Post("/api/auth/devices/offline", headers, body.dump(),
                   "application/json");
  } catch (...) {
  }
}

void PublicAccountClient::RemoveDeviceAsync(const std::string& device_key) {
  if (stopping_.load() || !IsSignedIn() || device_key.empty()) return;
  if (devices_inflight_.exchange(true)) return;
  if (devices_worker_.joinable()) devices_worker_.join();

  devices_worker_ = std::thread([this, device_key]() {
    std::string tok;
    if (RefreshAccessToken(&tok) && !tok.empty()) {
      PooledHttpsClient cli_guard(kOfficialPublicHttpsOrigin, 10);
      auto& cli = *cli_guard;
      httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
      const nlohmann::json body{{"device_key", device_key}};
      (void)cli.Post("/api/auth/devices/remove", headers, body.dump(),
                     "application/json");
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      cloud_devices_.erase(
          std::remove_if(cloud_devices_.begin(), cloud_devices_.end(),
                         [&](const CloudDevice& d) {
                           return d.device_key == device_key;
                         }),
          cloud_devices_.end());
      devices_dirty_.store(true);
      if (pending_event_.kind == EventKind::kIdle) {
        pending_event_ = {EventKind::kDevicesUpdated, {}, {}, {}};
      }
    }
    devices_inflight_.store(false);
  });
}

int PublicAccountClient::CooldownSeconds() const {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto now = std::chrono::steady_clock::now();
  if (cooldown_until_ <= now) return 0;
  const auto rem = std::chrono::duration_cast<std::chrono::seconds>(
                       cooldown_until_ - now)
                       .count();
  return static_cast<int>(std::max<long long>(1, rem));
}

void PublicAccountClient::JoinFinishedWorker() {
  if (!busy_.load() && worker_.joinable()) {
    worker_.join();
  }
  if (!heartbeat_inflight_.load() && heartbeat_worker_.joinable()) {
    heartbeat_worker_.join();
  }
  if (!sso_probing_.load() && sso_worker_.joinable()) {
    sso_worker_.join();
  }
  if (!devices_inflight_.load() && devices_worker_.joinable()) {
    devices_worker_.join();
  }
  if (!report_inflight_.load() && report_worker_.joinable()) {
    report_worker_.join();
  }
  if (!pass_inflight_.load() && pass_worker_.joinable()) {
    pass_worker_.join();
  }
}

bool PublicAccountClient::IsCrossServerPassCode(const std::string& raw) {
  std::string s = Trim(raw);
  std::string upper;
  upper.reserve(s.size());
  for (unsigned char c : s) {
    upper.push_back(static_cast<char>(std::toupper(c)));
  }
  if (upper.rfind("YUNDESK://PASS/", 0) == 0) {
    upper = upper.substr(15);
  }
  if (upper.rfind("YD-", 0) == 0) {
    upper = upper.substr(3);
  } else if (upper.rfind("YD", 0) == 0 && upper.size() == 10) {
    upper = upper.substr(2);
  } else {
    return false;
  }
  std::string norm;
  for (unsigned char c : upper) {
    if (std::isalnum(c)) norm.push_back(static_cast<char>(c));
  }
  return norm.size() == 8;
}

void PublicAccountClient::CreateCrossServerPassAsync(
    const std::string& peer_id, const std::string& signal_host,
    int signal_port, int ttl_sec) {
  if (stopping_.load() || peer_id.size() != 9 || signal_host.empty() ||
      signal_port <= 0) {
    return;
  }
  if (pass_inflight_.exchange(true)) return;
  if (pass_worker_.joinable()) pass_worker_.join();

  pass_worker_ = std::thread([this, peer_id, signal_host, signal_port, ttl_sec]() {
    PooledHttpsClient cli_guard(kOfficialPublicHttpsOrigin, 10);
    auto& cli = *cli_guard;
    const nlohmann::json body{
        {"peer_id", peer_id},
        {"signal_host", signal_host},
        {"signal_port", signal_port},
        {"ttl_sec", ttl_sec},
    };
    const auto res = cli.Post("/api/auth/pass/create", body.dump(), "application/json");
    Event ev{};
    if (res && res->status == 200) {
      try {
        const auto j = nlohmann::json::parse(res->body);
        const std::string code = JsonStr(j, "code");
        if (j.value("ok", false) && !code.empty()) {
          ev.kind = EventKind::kPassCreated;
          ev.pass_code = code;
          ev.message = "已复制一次性跨服码 " + code + "（10分钟有效，用完即焚）";
        } else {
          ev.kind = EventKind::kPassError;
          ev.message = JsonStr(j, "message");
          if (ev.message.empty()) ev.message = "生成一次性跨服码失败，请重试";
        }
      } catch (...) {
        ev.kind = EventKind::kPassError;
        ev.message = "生成一次性跨服码失败，请重试";
      }
    } else {
      ev.kind = EventKind::kPassError;
      ev.message = "生成一次性跨服码失败，请检查网络连接";
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = std::move(ev);
    }
    pass_inflight_.store(false);
  });
}

void PublicAccountClient::ResolveCrossServerPassAsync(const std::string& code,
                                                      bool for_terminal) {
  if (stopping_.load() || code.empty()) return;
  if (pass_inflight_.exchange(true)) return;
  if (pass_worker_.joinable()) pass_worker_.join();

  pass_worker_ = std::thread([this, code, for_terminal]() {
    PooledHttpsClient cli_guard(kOfficialPublicHttpsOrigin, 10);
    auto& cli = *cli_guard;
    const nlohmann::json body{{"code", code}};
    const auto res = cli.Post("/api/auth/pass/resolve", body.dump(), "application/json");
    Event ev{};
    ev.for_terminal = for_terminal;
    if (res && res->status == 200) {
      try {
        const auto j = nlohmann::json::parse(res->body);
        const std::string pid = DigitsOnly(JsonStr(j, "peer_id"));
        const std::string host = JsonStr(j, "signal_host");
        const int port = j.value("signal_port", 0);
        if (j.value("ok", false) && pid.size() == 9 && !host.empty() && port > 0) {
          ev.kind = EventKind::kPassResolved;
          ev.peer_id = pid;
          ev.signal_host = host;
          ev.signal_port = port;
        } else {
          ev.kind = EventKind::kPassError;
          ev.message = "一次性跨服凭证已失效或已被使用";
        }
      } catch (...) {
        ev.kind = EventKind::kPassError;
        ev.message = "一次性跨服凭证解析失败";
      }
    } else {
      ev.kind = EventKind::kPassError;
      if (res && !res->body.empty()) {
        try {
          const auto j = nlohmann::json::parse(res->body);
          ev.message = JsonStr(j, "message");
        } catch (...) {
        }
      }
      if (ev.message.empty()) {
        ev.message = "一次性跨服凭证已失效或已被使用";
      }
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = std::move(ev);
    }
    pass_inflight_.store(false);
  });
}

void PublicAccountClient::StartWorker(std::function<void()> task) {
  if (stopping_.load()) return;
  if (oauth_waiting_.load()) {
    CancelBrowserOAuth();
    if (worker_.joinable()) worker_.join();
  }
  if (busy_.exchange(true)) return;
  if (worker_.joinable()) worker_.join();
  worker_ = std::thread([this, task = std::move(task)]() {
    task();
    busy_.store(false);
  });
}

bool PublicAccountClient::RefreshAccessToken(std::string* out_access_token) {
  std::string rt;
  std::string cur_tok;
  std::int64_t exp = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    rt = refresh_token_;
    cur_tok = token_;
    exp = expires_at_;
  }
  const std::int64_t now = NowEpochSec();
  if (rt.empty()) {
    if (out_access_token) *out_access_token = cur_tok;
    return !cur_tok.empty();
  }
  if (!cur_tok.empty() && exp > now + 300) {
    if (out_access_token) *out_access_token = cur_tok;
    return true;
  }

  PooledHttpsClient cli_guard(kIyunciAccountIssuer, 12);
  auto& cli = *cli_guard;
  const nlohmann::json body{{"refresh_token", rt}};
  const auto res = cli.Post("/v1/auth/refresh", body.dump(), "application/json");
  if (!res) {
    if (out_access_token) *out_access_token = cur_tok;
    return !cur_tok.empty();
  }
  if (res->status == 401 || res->status == 403) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (refresh_token_ == rt) {
      ClearSessionLocked();
      pending_event_ = {EventKind::kSessionExpired, "SESSION_EXPIRED", {}, {}};
    }
    return false;
  }
  try {
    const auto j = nlohmann::json::parse(res->body);
    if (res->status == 200 && j.contains("data") && j["data"].is_object()) {
      const auto& d = j["data"];
      const std::string new_at = JsonStr(d, "access_token");
      const std::string new_rt = JsonStr(d, "refresh_token");
      const int ttl = d.value("expires_in", 7200);
      if (!new_at.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        token_ = new_at;
        if (!new_rt.empty()) refresh_token_ = new_rt;
        expires_at_ = NowEpochSec() + std::max(60, ttl);
        SaveToDiskLocked();
        if (out_access_token) *out_access_token = new_at;
        return true;
      }
    }
  } catch (...) {
  }
  if (out_access_token) *out_access_token = cur_tok;
  return !cur_tok.empty();
}

void PublicAccountClient::ProbeLocalSsoAsync() {
  if (stopping_.load() || IsSignedIn()) return;
  if (sso_probing_.exchange(true)) return;
  if (sso_worker_.joinable()) sso_worker_.join();

  sso_worker_ = std::thread([this]() {
    const auto candidates = ReadLocalSsoCandidates();
    if (candidates.empty()) {
      std::lock_guard<std::mutex> lock(mutex_);
      sso_candidate_token_.clear();
      sso_candidate_label_.clear();
      sso_probing_.store(false);
      return;
    }

    PooledHttpsClient cli_guard(kIyunciAccountIssuer, 8);
    auto& cli = *cli_guard;
    for (const auto& cand : candidates) {
      if (stopping_.load()) break;
      const std::string path = "/v1/auth/sso/peek?token=" + UrlEncode(cand);
      const auto res = cli.Get(path.c_str());
      if (!res || res->status != 200) continue;
      try {
        const auto j = nlohmann::json::parse(res->body);
        if (j.contains("data") && j["data"].is_object()) {
          const auto& d = j["data"];
          if (d.value("valid", false)) {
            std::string label = JsonStr(d, "phone_masked");
            if (label.empty()) label = JsonStr(d, "nickname");
            if (label.empty()) label = "云磁已登录账号";
            std::lock_guard<std::mutex> lock(mutex_);
            sso_candidate_token_ = cand;
            sso_candidate_label_ = label;
            pending_event_ = {EventKind::kSsoReady, {}, label, {}};
            sso_probing_.store(false);
            return;
          }
        }
      } catch (...) {
      }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    sso_candidate_token_.clear();
    sso_candidate_label_.clear();
    sso_probing_.store(false);
  });
}

void PublicAccountClient::LoginWithLocalSsoAsync(const std::string& device_name) {
  std::string sso_tok;
  std::string sso_lbl;
  std::string dev_id;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    sso_tok = sso_candidate_token_;
    sso_lbl = sso_candidate_label_;
    dev_id = device_id_;
  }
  if (sso_tok.empty()) {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_event_ = {EventKind::kError, "SSO_EXPIRED", {}, "本机免登凭证已失效，请使用验证码或浏览器登录"};
    return;
  }

  StartWorker([this, sso_tok, sso_lbl, dev_id, device_name]() {
    PooledHttpsClient cli_guard(kIyunciAccountIssuer, 15);
    auto& cli = *cli_guard;
    const std::string dev_name =
        device_name.empty() ? "YunDesk Desktop" : device_name;
    const nlohmann::json body{
        {"device_sso_token", sso_tok},
        {"app_id", kIyunciAppId},
        {"device",
         {{"device_id", dev_id},
          {"device_name", dev_name},
          {"platform", DesktopPlatformKey()}}},
    };
    const auto res =
        cli.Post("/v1/auth/sso/exchange", body.dump(), "application/json");
    if (!res) {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError, "NETWORK_ERROR", {}, {}};
      return;
    }
    try {
      const auto j = nlohmann::json::parse(res->body);
      if (res->status == 200 && j.contains("data") && j["data"].is_object()) {
        const auto& d = j["data"];
        const std::string at = JsonStr(d, "access_token");
        const std::string rt = JsonStr(d, "refresh_token");
        const int ttl = d.value("expires_in", 7200);
        const auto user_obj =
            d.contains("user") ? d["user"] : nlohmann::json::object();
        const std::string uid = JsonStr(user_obj, "uid");
        const std::string disp = ExtractUserDisplayLabel(user_obj, sso_lbl);
        if (!at.empty()) {
          WriteLocalSsoToken(sso_tok);
          AuthorizePublicNodeIp(at, disp, dev_name);
          std::lock_guard<std::mutex> lock(mutex_);
          uid_ = uid;
          email_ = disp;
          verified_email_ = ExtractVerifiedEmail(user_obj);
          verified_known_ = true;
          token_ = at;
          refresh_token_ = rt;
          expires_at_ = NowEpochSec() + std::max(60, ttl);
          SaveToDiskLocked();
          pending_event_ = {EventKind::kVerified, {}, email_, {}};
          return;
        }
      }
      std::lock_guard<std::mutex> lock(mutex_);
      sso_candidate_token_.clear();
      sso_candidate_label_.clear();
      pending_event_ = {EventKind::kError, JsonStr(j, "reason"), {},
                        JsonStr(j, "message")};
    } catch (...) {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError, "SSO_EXPIRED", {}, {}};
    }
  });
}

void PublicAccountClient::CancelBrowserOAuth() {
  oauth_cancel_.store(true);
  std::shared_ptr<httplib::Server> svr;
  {
    std::lock_guard<std::mutex> lock(oauth_mutex_);
    svr = oauth_server_;
  }
  if (svr) {
    svr->stop();
  }
}

void PublicAccountClient::StartBrowserOAuthAsync(
    std::function<bool(const std::string&)> open_url,
    const std::string& device_name) {
  if (!open_url) return;
  StartWorker([this, open_url = std::move(open_url), device_name]() {
    auto svr = std::make_shared<httplib::Server>();
    int bound_port = 0;
    for (int port : {29876, 29877, 29878}) {
      if (svr->bind_to_port("127.0.0.1", port)) {
        bound_port = port;
        break;
      }
    }
    if (bound_port == 0) {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError, "OAUTH_PORT_BUSY", {},
                        "本地授权回调端口被占用，请使用邮箱验证码登录"};
      return;
    }

    const auto verifier_raw = RandomBytes(32);
    const std::string code_verifier =
        Base64UrlEncode(verifier_raw.data(), verifier_raw.size());
    const auto challenge_sha = Sha256Bytes(code_verifier);
    const std::string code_challenge =
        Base64UrlEncode(challenge_sha.data(), challenge_sha.size());
    const std::string state = RandomHex(16);
    const std::string redirect_uri =
        "http://127.0.0.1:" + std::to_string(bound_port) + "/auth/callback";

    std::mutex cb_mu;
    std::string auth_code;
    std::string cb_error;
    std::atomic<bool> got_callback{false};

    svr->Get("/auth/callback",
             [&](const httplib::Request& req, httplib::Response& res) {
               const std::string got_state = req.get_param_value("state");
               const std::string got_code = req.get_param_value("code");
               {
                 std::lock_guard<std::mutex> lk(cb_mu);
                 if (got_state != state || got_code.empty()) {
                   cb_error = "OAUTH_STATE_MISMATCH";
                 } else {
                   auth_code = got_code;
                 }
               }
               got_callback.store(true);
               const bool ok = (got_state == state && !got_code.empty());
               res.set_content(
                   "<!doctype html><html><head><meta charset='utf-8'><title>" +
                       Tr(ok ? "YunDesk 登录成功" : "YunDesk 授权失败") +
                       "</title></head>"
                       "<body dir='auto' style='font-family:system-ui,-apple-system,sans-serif;"
                       "padding:48px;text-align:center;color:#0f172a'><h2>" +
                       Tr(ok ? "云磁统一账户授权成功" : "授权校验未通过") +
                       "</h2><p style='color:#475569'>" +
                       Tr(ok ? "已自动登录 YunDesk 客户端，您现在可以关闭此浏览器标签页。"
                             : "请返回 YunDesk 重新发起登录。") +
                       "</p>" +
                       (ok ? "<script>setTimeout(()=>window.close(),1200);</script>" : "") +
                       "</body></html>",
                   "text/html; charset=utf-8");
             });

    {
      std::lock_guard<std::mutex> lock(oauth_mutex_);
      oauth_server_ = svr;
    }
    oauth_cancel_.store(false);
    oauth_waiting_.store(true);

    const std::string authorize_url =
        std::string(kIyunciAccountIssuer) + "/authorize?client_id=" +
        kIyunciAppId + "&redirect_uri=" + UrlEncode(redirect_uri) +
        "&state=" + UrlEncode(state) +
        "&code_challenge=" + UrlEncode(code_challenge) +
        "&code_challenge_method=S256";

    {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {
          EventKind::kOAuthPending, {}, {},
          "已在浏览器打开云磁统一账户授权页（若浏览器已登录将自动免输验证码完成）"};
    }

    if (!open_url(authorize_url)) {
      oauth_waiting_.store(false);
      {
        std::lock_guard<std::mutex> lock(oauth_mutex_);
        oauth_server_.reset();
      }
      svr->stop();
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError, "BROWSER_OPEN_FAILED", {},
                        "无法打开系统浏览器，请直接使用邮箱验证码登录"};
      return;
    }

    std::thread stopper([this, svr, &got_callback]() {
      const auto deadline =
          std::chrono::steady_clock::now() + std::chrono::seconds(180);
      while (!stopping_.load() && !oauth_cancel_.load() &&
             std::chrono::steady_clock::now() < deadline) {
        if (got_callback.load()) {
          std::this_thread::sleep_for(std::chrono::milliseconds(150));
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
      }
      svr->stop();
    });

    (void)svr->listen_after_bind();
    if (stopper.joinable()) stopper.join();
    oauth_waiting_.store(false);
    {
      std::lock_guard<std::mutex> lock(oauth_mutex_);
      oauth_server_.reset();
    }

    if (stopping_.load() || oauth_cancel_.load()) {
      return;
    }
    std::string final_code;
    std::string final_err;
    {
      std::lock_guard<std::mutex> lk(cb_mu);
      final_code = auth_code;
      final_err = cb_error;
    }
    if (final_code.empty()) {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {
          EventKind::kError,
          final_err.empty() ? "OAUTH_TIMEOUT" : final_err,
          {},
          final_err.empty() ? "浏览器授权超时，请重试或使用验证码登录"
                            : "浏览器授权校验失败，请重试"};
      return;
    }

    PooledHttpsClient cli_guard(kIyunciAccountIssuer, 15);
    auto& cli = *cli_guard;
    const nlohmann::json tok_req{
        {"grant_type", "authorization_code"},
        {"code", final_code},
        {"code_verifier", code_verifier},
        {"client_id", kIyunciAppId},
        {"redirect_uri", redirect_uri},
    };
    const auto tok_res =
        cli.Post("/v1/oauth/token", tok_req.dump(), "application/json");
    if (!tok_res) {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError, "NETWORK_ERROR", {}, {}};
      return;
    }
    try {
      const auto tj = nlohmann::json::parse(tok_res->body);
      if (tok_res->status != 200 || !tj.contains("data") ||
          !tj["data"].is_object()) {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_event_ = {EventKind::kError, JsonStr(tj, "reason"), {},
                          JsonStr(tj, "message")};
        return;
      }
      const auto& td = tj["data"];
      const std::string at = JsonStr(td, "access_token");
      const std::string rt = JsonStr(td, "refresh_token");
      const int ttl = td.value("expires_in", 7200);
      if (at.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_event_ = {EventKind::kError, "OAUTH_TOKEN_EMPTY", {}, {}};
        return;
      }

      std::string uid;
      std::string disp = "云磁统一账户";
      std::string verified;
      httplib::Headers me_headers = {{"Authorization", "Bearer " + at}};
      if (const auto me_res = cli.Get("/v1/me", me_headers)) {
        if (me_res->status == 200) {
          const auto mj = nlohmann::json::parse(me_res->body);
          if (mj.contains("data") && mj["data"].is_object()) {
            uid = JsonStr(mj["data"], "uid");
            disp = ExtractUserDisplayLabel(mj["data"], {});
            verified = ExtractVerifiedEmail(mj["data"]);
          }
        }
      }

      const std::string dev_name =
          device_name.empty() ? "YunDesk Desktop" : device_name;
      AuthorizePublicNodeIp(at, disp, dev_name);

      std::lock_guard<std::mutex> lock(mutex_);
      uid_ = uid;
      email_ = disp;
      verified_email_ = verified;
      verified_known_ = !verified.empty();  // Or the answer has not come.
      token_ = at;
      refresh_token_ = rt;
      expires_at_ = NowEpochSec() + std::max(60, ttl);
      SaveToDiskLocked();
      pending_event_ = {EventKind::kVerified, {}, email_, {}};
    } catch (...) {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError, "OAUTH_FAILED", {},
                        "统一账户令牌交换失败，请重试"};
    }
  });
}

void PublicAccountClient::SendCodeAsync(const std::string& raw_input,
                                        const std::string& lang_code) {
  const auto classified = ClassifyAccountInput(raw_input);
  if (classified.kind != ClassifiedAccount::Kind::kEmail) {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_event_ = {EventKind::kError, "INVALID_EMAIL", {},
                      "请输入有效的邮箱地址"};
    return;
  }
  if (CooldownSeconds() > 0) return;

  StartWorker([this, classified, lang_code]() {
    PooledHttpsClient cli_guard(kIyunciAccountIssuer, 15);
    auto& cli = *cli_guard;
    httplib::Headers headers = {{"X-Lang", LangHeaderFor(lang_code)}};
    const bool is_phone =
        (classified.kind == ClassifiedAccount::Kind::kPhone);
    const nlohmann::json body =
        is_phone ? nlohmann::json{{"phone", classified.normalized},
                                  {"app_id", kIyunciAppId}}
                 : nlohmann::json{{"email", classified.normalized},
                                  {"app_id", kIyunciAppId}};
    const char* path =
        is_phone ? "/v1/auth/sms/send" : "/v1/auth/email/send";
    const auto res = cli.Post(path, headers, body.dump(), "application/json");
    std::lock_guard<std::mutex> lock(mutex_);
    if (!res) {
      pending_event_ = {EventKind::kError, "NETWORK_ERROR", {}, {}};
      return;
    }
    try {
      const auto j = nlohmann::json::parse(res->body);
      if (res->status == 200 && j.value("code", 0) == 200) {
        cooldown_until_ =
            std::chrono::steady_clock::now() + std::chrono::seconds(60);
        pending_event_ = {
            EventKind::kCodeSent,
            is_phone ? "PHONE" : "EMAIL",
            classified.normalized,
            JsonStr(j, "message"),
        };
        return;
      }
      pending_event_ = {EventKind::kError,
                        JsonStr(j, "reason").empty() ? "SEND_CODE_FAILED"
                                                     : JsonStr(j, "reason"),
                        {}, JsonStr(j, "message")};
    } catch (...) {
      pending_event_ = {EventKind::kError, "SEND_CODE_FAILED", {}, {}};
    }
  });
}

void PublicAccountClient::VerifyCodeAsync(const std::string& raw_input,
                                          const std::string& raw_code,
                                          const std::string& device_name) {
  const auto classified = ClassifyAccountInput(raw_input);
  const std::string code = DigitsOnly(raw_code);
  if (classified.kind != ClassifiedAccount::Kind::kEmail ||
      code.size() != 6) {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_event_ = {EventKind::kError, "MISSING_EMAIL_OR_CODE", {},
                      "请输入邮箱地址和 6 位数字验证码"};
    return;
  }

  std::string dev_id;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    dev_id = device_id_;
  }

  StartWorker([this, classified, code, dev_id, device_name]() {
    PooledHttpsClient cli_guard(kIyunciAccountIssuer, 15);
    auto& cli = *cli_guard;
    const std::string dev_name =
        device_name.empty() ? "YunDesk Desktop" : device_name;
    const bool is_phone =
        (classified.kind == ClassifiedAccount::Kind::kPhone);
    nlohmann::json body{
        {"app_id", kIyunciAppId},
        {"code", code},
        {"device",
         {{"device_id", dev_id},
          {"device_name", dev_name},
          {"platform", DesktopPlatformKey()}}},
    };
    if (is_phone) {
      body["phone"] = classified.normalized;
    } else {
      body["email"] = classified.normalized;
    }
    const char* path =
        is_phone ? "/v1/auth/login/phone" : "/v1/auth/login/email";
    const auto res = cli.Post(path, body.dump(), "application/json");
    if (!res) {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError, "NETWORK_ERROR", {}, {}};
      return;
    }
    try {
      const auto j = nlohmann::json::parse(res->body);
      if (res->status == 200 && j.contains("data") && j["data"].is_object()) {
        const auto& d = j["data"];
        const std::string at = JsonStr(d, "access_token");
        const std::string rt = JsonStr(d, "refresh_token");
        const std::string sso = JsonStr(d, "device_sso_token");
        const int ttl = d.value("expires_in", 7200);
        const auto user_obj =
            d.contains("user") ? d["user"] : nlohmann::json::object();
        const std::string uid = JsonStr(user_obj, "uid");
        const std::string disp =
            ExtractUserDisplayLabel(user_obj, classified.normalized);
        if (!at.empty()) {
          if (!sso.empty()) WriteLocalSsoToken(sso);
          AuthorizePublicNodeIp(at, disp, dev_name);

          std::lock_guard<std::mutex> lock(mutex_);
          uid_ = uid;
          email_ = disp;
          // The code that was sent to it proves an address.
          verified_email_ = classified.kind == ClassifiedAccount::Kind::kEmail
                                ? classified.normalized
                                : ExtractVerifiedEmail(user_obj);
          verified_known_ = true;
          token_ = at;
          refresh_token_ = rt;
          expires_at_ = NowEpochSec() + std::max(60, ttl);
          SaveToDiskLocked();
          pending_event_ = {EventKind::kVerified, {}, email_, {}};
          return;
        }
      }
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError,
                        JsonStr(j, "reason").empty() ? "INVALID_CODE"
                                                     : JsonStr(j, "reason"),
                        {}, JsonStr(j, "message")};
    } catch (...) {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError, "INVALID_CODE", {}, {}};
    }
  });
}

void PublicAccountClient::HeartbeatAsync() {
  if (stopping_.load()) return;
  if (!IsSignedIn()) return;
  if (heartbeat_inflight_.exchange(true)) return;
  if (heartbeat_worker_.joinable()) heartbeat_worker_.join();

  heartbeat_worker_ = std::thread([this]() {
    std::string tok;
    if (!RefreshAccessToken(&tok) || tok.empty()) {
      heartbeat_inflight_.store(false);
      return;
    }
    std::string label;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      label = email_;
    }
    PooledHttpsClient cli_guard(kOfficialPublicHttpsOrigin, 10);
    auto& cli = *cli_guard;
    httplib::Headers headers = {
        {"Authorization", "Bearer " + tok},
        {"X-Account-Label", label},
    };
    const nlohmann::json hb_body{{"account", label}};
    auto res = cli.Post("/api/auth/heartbeat", headers, hb_body.dump(),
                        "application/json");
    if (res && res->status == 401) {
      // Force one refresh attempt if access token expired ahead of clock
      {
        std::lock_guard<std::mutex> lock(mutex_);
        expires_at_ = 0;
      }
      std::string refreshed;
      if (RefreshAccessToken(&refreshed) && !refreshed.empty() &&
          refreshed != tok) {
        httplib::Headers retry_headers = {
            {"Authorization", "Bearer " + refreshed},
            {"X-Account-Label", label},
        };
        res = cli.Post("/api/auth/heartbeat", retry_headers, hb_body.dump(),
                       "application/json");
      }
      if (res && res->status == 401) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (refresh_token_.empty()) {
          ClearSessionLocked();
          pending_event_ = {EventKind::kSessionExpired, "SESSION_EXPIRED", {},
                            {}};
        }
      }
    }
    heartbeat_inflight_.store(false);
  });
}

void PublicAccountClient::SignOutAsync() {
  StartWorker([this]() {
    std::string tok;
    std::string rt;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      tok = token_;
      rt = refresh_token_;
      ClearSessionLocked();
    }
    if (!tok.empty()) {
      PooledHttpsClient pub_cli_guard(kOfficialPublicHttpsOrigin, 8);
      auto& pub_cli = *pub_cli_guard;
      httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
      (void)pub_cli.Post("/api/auth/logout", headers, "{}", "application/json");
    }
    if (!tok.empty() && !rt.empty()) {
      PooledHttpsClient ac_cli_guard(kIyunciAccountIssuer, 8);
      auto& ac_cli = *ac_cli_guard;
      httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
      const nlohmann::json body{{"refresh_token", rt}};
      (void)ac_cli.Post("/v1/auth/logout", headers, body.dump(),
                        "application/json");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_event_ = {EventKind::kSignedOut, {}, {}, {}};
  });
}

void PublicAccountClient::DeleteAccountAsync() {
  StartWorker([this]() {
    std::string tok;
    (void)RefreshAccessToken(&tok);
    bool has_refresh = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (tok.empty()) tok = token_;
      has_refresh = !refresh_token_.empty();
    }
    if (!tok.empty() && (has_refresh || tok.rfind("eyJ", 0) == 0)) {
      PooledHttpsClient ac_cli_guard(kIyunciAccountIssuer, 12);
      auto& ac_cli = *ac_cli_guard;
      httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
      const auto ac_res =
          ac_cli.Delete("/v1/me/apps/yundesk", headers, "{}", "application/json");
      if (!ac_res ||
          (ac_res->status != 200 && ac_res->status != 401 &&
           ac_res->status != 404)) {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_event_ = {EventKind::kError, "DELETE_FAILED", {}, {}};
        return;
      }
    }
    if (!tok.empty()) {
      PooledHttpsClient pub_cli_guard(kOfficialPublicHttpsOrigin, 10);
      auto& pub_cli = *pub_cli_guard;
      httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
      (void)pub_cli.Post("/api/auth/delete-account", headers, "{}",
                         "application/json");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    ClearSessionLocked();
    pending_event_ = {EventKind::kAccountDeleted, {}, {}, {}};
  });
}

PublicAccountClient::Event PublicAccountClient::PollEvent() {
  JoinFinishedWorker();
  if (!devices_inflight_.load() && refetch_devices_.exchange(false)) FetchDevicesAsync();
  std::lock_guard<std::mutex> lock(mutex_);
  Event out = std::move(pending_event_);
  pending_event_ = {};
  return out;
}

}  // namespace crossdesk
