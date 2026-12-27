// The account client against a server on this computer. Reports end on their own
// threads and ask for the list of devices, while the window polls for events.
// Both used to join the same thread now and then, which ended the application.
#include <httplib.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

#define _RD_LOG_H_
#define LOG_INFO(...) ((void)0)
#define LOG_WARN(...) ((void)0)
#define LOG_ERROR(...) ((void)0)

static int port = 0;
namespace httplib {
// Whatever address is asked for, the server below answers.
struct LocalClient : Client {
  explicit LocalClient(const std::string&) : Client("127.0.0.1", ::port) {}
};
}  // namespace httplib
#define Client LocalClient
#include "../src/version_checker/public_account_client.cpp"
#undef Client

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::cerr << __FILE__ << ":" << __LINE__ << ": " #condition << std::endl; \
      std::_Exit(1);                                                           \
    }                                                                          \
  } while (0)

int main() {
  using namespace std::chrono_literals;
  std::atomic<int> reports{0}, lists{0};
  std::atomic<bool> slow{false};
  httplib::Server server;
  server.Post("/api/auth/devices/register", [&](const httplib::Request&, httplib::Response& res) {
    ++reports;
    res.set_content(R"({"ok":true})", "application/json");
  });
  server.Post("/api/auth/devices/offline", [](const httplib::Request&, httplib::Response& res) {
    res.set_content("{}", "application/json");
  });
  server.Get("/api/auth/devices", [&](const httplib::Request&, httplib::Response& res) {
    ++lists;
    if (slow) std::this_thread::sleep_for(200ms);
    res.set_content(R"({"ok":true,"devices":[]})", "application/json");
  });
  port = server.bind_to_any_port("127.0.0.1");
  CHECK(port > 0);
  std::thread serving([&] { server.listen_after_bind(); });
  server.wait_until_ready();

  const auto file = std::filesystem::temp_directory_path() /
                    ("account-threads-" + std::to_string(std::random_device{}()) + ".json");
  std::ofstream(file) << R"({"uid":"u","email":"someone@example.com","verified_email":"",)"
                         R"("token":"t","device_id":"yd-0123456789abcdef"})";
  {
    crossdesk::PublicAccountClient account(file);
    CHECK(account.IsSignedIn());
    const auto until = [&](auto done) {
      for (const auto end = std::chrono::steady_clock::now() + 5s;
           !done() && std::chrono::steady_clock::now() < end;)
        account.PollEvent(), std::this_thread::sleep_for(1ms);
      return done();
    };
    // A report is followed by a new list.
    account.ReportDeviceAsync("123456789", "example.com", 9099, "Mac");
    CHECK(until([&] { return lists > 0; }));

    for (const auto end = std::chrono::steady_clock::now() + 8s;
         std::chrono::steady_clock::now() < end;) {
      account.ReportDeviceAsync("123456789", "example.com", 9099, "Mac");
      account.PollEvent();
    }
    CHECK(reports > 100);

    // A change that falls into a running request is not forgotten.
    slow = true;
    const int before = lists;
    account.FetchDevicesAsync();
    CHECK(until([&] { return lists > before; }));
    account.SetClipIdentity({std::string(64, 'a'), "clip1-macos-x", "clip-x.invalid", "Mac", "{}"});
    CHECK(until([&] { return lists > before + 1; }));
    slow = false;
  }
  server.stop();
  serving.join();
  std::error_code ec;
  std::filesystem::remove(file, ec);
  std::cout << "public account thread tests passed (" << reports << " reports)" << std::endl;
}
