#include "official_service.h"

#include <cctype>
#include <iostream>
#include <string>

#include "official_service_account.h"

using crossdesk::IsOfficialServiceHost;

int main(int argc, char** argv) {
  const struct {
    const char* address;
    bool official;
  } cases[] = {
      // The official service, in every way it can be written.
      {"yundesk-pub.iyunci.cn", true},
      {"signal.iyunci.cn", true},
      {"id.iyunci.cn", true},
      {crossdesk::kBuiltInSignalHost, true},
      {"YunDesk-Pub.IYUNCI.cn", true},
      {"yundesk-pub.iyunci.cn:443", true},
      {"  yundesk-pub.iyunci.cn\n", true},
      {"wss://yundesk-pub.iyunci.cn/signal?x=1", true},
      {"HTTPS://signal.iyunci.cn:9099/", true},
      {"wss://user:secret@signal.iyunci.cn", true},
      {"signal.iyunci.cn.", true},
      // What cannot be understood counts as official.
      {"", true},
      {"   ", true},
      {"wss://", true},
      {"/path", true},
      {":9099", true},
      {"[::1", true},
      {"[example.com]:1", true},
      {"example.com:port", true},
      {"exa mple.com", true},
      {"exam\xc3\xa9ple.com", true},
      {"a..b", true},
      {"731407761", true},
      {"0x7f.0.0.1", true},
      {"0177.0.0.1", true},
      {"127.0.25745", true},
      {"300.1.1.1", true},
      // Servers of our users.
      {"example.com", false},
      {"my-server.example.com/signal-path", false},
      {"wss://my-server.example.com:9099", false},
      {"nas.iyunci.cn", false},      // The domain alone proves nothing.
      {"yundesk-pub.iyunci.cn.example.com", false},
      {"xyundesk-pub.iyunci.cn", false},
      {"iyunci.cn", false},
      {"signal.iyunci.cn@example.com", false},
      {"198.51.100.10", false},
      {"192.168.1.20:9099", false},
      {"[2001:db8::7]:9099", false},
      {"2001:db8::7", false},
      {"fe80::1%en0", false},
      {"localhost", false},
      {"nas", false},
      {"server-2", false},
  };
  int failed = 0;
  for (const auto& test : cases)
    if (IsOfficialServiceHost(test.address) != test.official) {
      std::cerr << "\"" << test.address << "\" should " << (test.official ? "" : "not ")
                << "be official\n";
      ++failed;
    }
  for (const char* account : {"", " ", "someone@example.com", "@iyunci.cn"})
    failed += crossdesk::MayUseOfficialRelay(account);
  const auto allowed = crossdesk::clipsync::Sha256Hex("someone@example.com");
  for (const char* account : {"someone@example.com", " SomeOne@Example.COM\n"})
    failed += !crossdesk::MayUseOfficialRelay(account, allowed);
  for (const char* account : {"", "s***e@example.com", "someone@example.com.cn", "some one@example.com",
                              allowed.c_str()})
    failed += crossdesk::MayUseOfficialRelay(account, allowed);
  // An account that is allowed may be given to check it: it is not written here.
  if (argc > 1) {
    std::string account = argv[1];
    failed += !crossdesk::MayUseOfficialRelay(account);
    failed += crossdesk::MayUseOfficialRelay("x" + account);
    failed += crossdesk::MayUseOfficialRelay(account + ".example.com");
    for (auto& c : account) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    failed += !crossdesk::MayUseOfficialRelay("  " + account + "\n");
  }
  if (!failed) std::cout << "official_service_test passed\n";
  return failed != 0;
}
