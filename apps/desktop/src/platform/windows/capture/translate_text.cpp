#include "platform/windows/capture/translate_text.h"

#include <winhttp.h>

#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#include "features/capture/text_replace.h"
#include "features/capture/translate_common.h"
#include "rd_log.h"

namespace crossdesk {
namespace capture {

namespace {

constexpr wchar_t kFirstHost[] = L"translate.googleapis.com";
constexpr wchar_t kSecondHost[] = L"api.mymemory.translated.net";

// A new connection costs several times more than the translation itself. WinHTTP
// keeps connections open as long as these handles live.
struct Http {
  HINTERNET session = nullptr;
  HINTERNET first = nullptr;
  HINTERNET second = nullptr;

  Http() {
    session = WinHttpOpen(L"Mozilla/5.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                          WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return;
    WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000);
    first = WinHttpConnect(session, kFirstHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    second = WinHttpConnect(session, kSecondHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
  }
  ~Http() {
    for (const HINTERNET handle : {first, second, session}) {
      if (handle) WinHttpCloseHandle(handle);
    }
  }
  Http(const Http&) = delete;
  Http& operator=(const Http&) = delete;
};

// UI thread only. Requests that are still running keep theirs.
std::shared_ptr<Http>& SharedHttp() {
  static std::shared_ptr<Http> http;
  if (!http) http = std::make_shared<Http>();
  return http;
}

// Makes the next request open a new connection. One that was kept can be dead: the
// server or a proxy closes it when idle, the computer slept, or the network changed.
void LeaveConnections(const std::shared_ptr<Http>& http) {
  if (SharedHttp() == http) SharedHttp().reset();
}

struct HttpHandle {
  HINTERNET handle = nullptr;
  ~HttpHandle() { if (handle) WinHttpCloseHandle(handle); }
};

// Worker thread. Empty unless the server has answered with success; `answered` gets the
// status, and stays 0 when it has not answered at all.
std::string Request(HINTERNET connection, const wchar_t* method, const std::wstring& path,
                    std::string body, DWORD* answered = nullptr) {
  if (!connection) return {};
  HttpHandle request{WinHttpOpenRequest(connection, method, path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
  if (!request.handle) return {};
  const wchar_t* headers = body.empty()
      ? WINHTTP_NO_ADDITIONAL_HEADERS
      : L"Content-Type: application/x-www-form-urlencoded;charset=UTF-8";
  DWORD status = 0;
  DWORD size = sizeof(status);
  if (!WinHttpSendRequest(request.handle, headers, body.empty() ? 0 : static_cast<DWORD>(-1),
                          body.empty() ? WINHTTP_NO_REQUEST_DATA : body.data(),
                          static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0) ||
      !WinHttpReceiveResponse(request.handle, nullptr) ||
      !WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
    return {};
  }
  if (answered) *answered = status;
  if (status / 100 != 2) {
    LOG_WARN("Translation service answered with status {}", status);
    return {};
  }
  std::string answer;
  DWORD available = 0;
  while (WinHttpQueryDataAvailable(request.handle, &available) && available > 0 &&
         answer.size() < 8 * 1024 * 1024) {
    std::string chunk(available, '\0');
    DWORD read = 0;
    if (!WinHttpReadData(request.handle, chunk.data(), available, &read) || read == 0) break;
    answer.append(chunk, 0, read);
  }
  return answer;
}

// The first service does not answer everywhere. When it has not within this time,
// the second one is asked as well and the first good answer is used.
constexpr unsigned kSecondServiceDelay = 1200;
// Without an answer after this time the first service is asked once more over a new
// connection. Long texts take longer.
unsigned FreshConnectionDelay(size_t characters) {
  return static_cast<unsigned>(std::min<size_t>(1500 + characters / 4, 4000));
}
// After that, both are asked at once for this long.
constexpr ULONGLONG kSlowServiceMemory = 300 * 1000;
constexpr size_t kSecondServiceMaxCharacters = 500;
// The first service refuses a network that asks too often. Going on would only make it
// last longer, so it is left alone for this long.
constexpr ULONGLONG kRefusalMemory = 600 * 1000;
constexpr DWORD kTooManyRequests = 429;
constexpr size_t kRemembered = 300;

// UI thread only.
struct State {
  ULONGLONG first_slow_until = 0;
  ULONGLONG first_refused_until = 0;
  ULONGLONG last_request = 0;
  std::map<std::string, std::string> answers;  // of this run, in memory only
  std::deque<std::string> order;
};
State& TheState() {
  static State state;
  return state;
}

// One translation, answered by whichever service is first. UI thread only.
struct Job {
  std::string text;
  std::string target;
  std::string key;
  std::function<void(const std::string&, const std::string&)> done;
  bool finished = false;
  bool second_asked = false;
  bool refused = false;
  int first_asked = 0;
  int first_running = 0;
  int running = 0;  // of both
};

void Remember(const std::string& key, const std::string& translated);

void Finish(const std::shared_ptr<Job>& job, const std::string& translated) {
  if (job->finished || (translated.empty() && job->running > 0)) return;
  job->finished = true;
  if (translated.empty()) {
    job->done("", job->refused ? localization::Tr("Google 暂时限制了请求，请稍后再试，或接入自己的大模型")
                               : localization::Tr("翻译请求失败，请检查网络连接"));
    return;
  }
  Remember(job->key, translated);
  job->done(translated, "");
}

void AskSecondService(const std::shared_ptr<Job>& job) {
  if (job->finished || job->second_asked) return;
  job->second_asked = true;
  // It refuses longer texts, so do not send them at all.
  if (DecodeUtf8(job->text).size() > kSecondServiceMaxCharacters) return;
  ++job->running;
  std::thread([job, http = SharedHttp(), text = job->text, target = job->target] {
    const std::string answer =
        Request(http->second, L"GET",
                Wide("/get?q=" + EscapeQuery(text) + "&langpair=Autodetect%7C" + target), {});
    RunOnUi([job, translated = ParseMyMemoryTranslation(answer)] {
      --job->running;
      Finish(job, translated);
    });
  }).detach();
}

void AskFirstService(const std::shared_ptr<Job>& job) {
  if (job->finished || job->first_asked >= 2) return;
  ++job->first_asked;
  ++job->first_running;
  ++job->running;
  std::thread([job, http = SharedHttp(), text = job->text, target = job->target] {
    // The text goes in the body: a full page of Chinese does not fit in a URL.
    DWORD status = 0;
    const std::string answer =
        Request(http->first, L"POST",
                Wide("/translate_a/single?client=gtx&sl=auto&tl=" + target + "&dt=t"),
                "q=" + EscapeQuery(text), &status);
    RunOnUi([job, http, status, translated = ParseGoogleTranslation(answer)] {
      --job->first_running;
      --job->running;
      if (!translated.empty()) {
        TheState().first_slow_until = 0;
        Finish(job, translated);
        return;
      }
      // Only a lost connection is worth another try, not a refusal.
      if (status == kTooManyRequests) {
        TheState().first_refused_until = GetTickCount64() + kRefusalMemory;
        job->refused = true;
        job->first_asked = 2;  // not once more over a new connection
      }
      if (status == 0) {
        LeaveConnections(http);
        AskFirstService(job);
      }
      if (job->first_running > 0) return;
      TheState().first_slow_until = GetTickCount64() + kSlowServiceMemory;
      AskSecondService(job);
      Finish(job, "");
    });
  }).detach();
}

// Google left mainland China and what it still offers cannot be reached from there.
// Asking it anyway would only cost time and send the text abroad.
bool InMainlandChina() {
  return GetUserGeoID(GEOCLASS_NATION) == 45;  // Hong Kong, Macao and Taiwan have others
}

bool AsksGoogle(const TranslationSettings& settings) {
  return settings.source == TranslationSource::Google ||
         (settings.source == TranslationSource::Automatic && !InMainlandChina());
}

TranslationSettings& Settings() {
  static TranslationSettings settings;
  return settings;
}

void Remember(const std::string& key, const std::string& translated) {
  State& state = TheState();
  if (state.answers.emplace(key, translated).second) state.order.push_back(key);
  while (state.order.size() > kRemembered) {
    state.answers.erase(state.order.front());
    state.order.pop_front();
  }
}

std::string SystemMessage(DWORD error) {
  wchar_t text[256] = {};
  const DWORD length = FormatMessageW(
      FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      GetModuleHandleW(L"winhttp.dll"), error, 0, text, 255, nullptr);
  std::string message = Narrow(std::wstring(text, length));
  while (!message.empty() && static_cast<unsigned char>(message.back()) <= ' ') message.pop_back();
  return message.empty() ? std::to_string(error) : message;
}

// Worker thread.
HttpAnswer Send(const HttpRequest& asked) {
  const auto failed = [] { return HttpAnswer{0, "", SystemMessage(GetLastError())}; };
  const std::wstring url = Wide(asked.url);
  URL_COMPONENTS parts{};
  parts.dwStructSize = sizeof(parts);
  parts.dwHostNameLength = parts.dwUrlPathLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return failed();
  const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
  const std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
  const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;

  HttpHandle session{WinHttpOpen(L"YunDesk", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                 WINHTTP_NO_PROXY_BYPASS, 0)};
  if (!session.handle) return failed();
  WinHttpSetTimeouts(session.handle, 5000, 10000, asked.timeout_seconds * 1000, asked.timeout_seconds * 1000);
  HttpHandle connection{WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0)};
  if (!connection.handle) return failed();
  HttpHandle request{WinHttpOpenRequest(connection.handle, Wide(asked.method).c_str(), path.c_str(), nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        secure ? WINHTTP_FLAG_SECURE : 0)};
  if (!request.handle) return failed();
  DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
  WinHttpSetOption(request.handle, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never));
  std::wstring headers;
  for (const auto& [name, value] : asked.headers) headers += Wide(name + ": " + value) + L"\r\n";
  std::string body = asked.body;
  DWORD status = 0;
  DWORD size = sizeof(status);
  if (!WinHttpSendRequest(request.handle, headers.c_str(), static_cast<DWORD>(-1),
                          body.empty() ? WINHTTP_NO_REQUEST_DATA : body.data(),
                          static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0) ||
      !WinHttpReceiveResponse(request.handle, nullptr) ||
      !WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
    return failed();
  }
  HttpAnswer answer;
  DWORD available = 0;
  for (;;) {
    if (!WinHttpQueryDataAvailable(request.handle, &available)) return failed();
    if (available == 0) break;
    std::string chunk(available, '\0');
    DWORD read = 0;
    if (!WinHttpReadData(request.handle, chunk.data(), available, &read)) return failed();
    if (read == 0) break;
    answer.body.append(chunk, 0, read);
    if (answer.body.size() > 8 * 1024 * 1024) return {0, "", "8 MB"};
  }
  answer.status = static_cast<int>(status);
  return answer;
}

}  // namespace

HttpCall SystemHttp() {
  return [](const HttpRequest& request, std::function<void(const HttpAnswer&)> done) {
    std::thread([request, done = std::move(done)] {
      RunOnUi([done, answer = Send(request)] { done(answer); });
    }).detach();
  };
}

void SetTranslationSettings(const TranslationSettings& settings) { Settings() = settings; }

std::string TranslatedLabel(const std::string& target) {
  const std::string name = TranslateLanguageName(target);
  if (AsksGoogle(Settings())) return localization::Tr("已译为 {0} · 由在线翻译服务提供", {name});
  return localization::Tr("已译为 {0}", {name}) + " · " + localization::Tr("我的大模型");
}

void TestTranslationSettings(const TranslationSettings& settings,
                             std::function<void(bool, const std::string&)> done) {
  // Not from the memory: the point is whether the service answers.
  const auto forget = [] {
    TheState().answers.clear();
    TheState().order.clear();
  };
  const TranslationSettings before = Settings();
  Settings() = settings;
  forget();
  TheState().first_refused_until = 0;
  TranslateTextAsync("Good morning", "zh-CN",
                     [done = std::move(done), forget](const std::string& translated, const std::string& error) {
                       forget();
                       done(error.empty(), error.empty() ? translated : error);
                     });
  Settings() = before;
}

void PrepareTranslation() {
  if (!AsksGoogle(Settings())) return;
  State& state = TheState();
  const ULONGLONG now = GetTickCount64();
  if (state.last_request != 0 && now - state.last_request < 20000) return;
  if (now < state.first_refused_until) return;
  state.last_request = now;
  std::thread([http = SharedHttp()] { Request(http->first, L"HEAD", L"/generate_204", {}); }).detach();
}

void TranslateTextAsync(const std::string& text, const std::string& target_language,
                        std::function<void(const std::string& translated, const std::string& error)>
                            done) {
  if (!done) return;
  auto job = std::make_shared<Job>();
  job->text = text;
  job->target = target_language;
  const TranslationSettings settings = Settings();
  // Translations of one service are not those of another.
  job->key = std::string(TranslationSourceName(settings.source)) + " " + settings.model.url + " " +
             settings.model.model + " " + target_language + "\n" + text;
  job->done = std::move(done);
  State& state = TheState();
  const auto known = state.answers.find(job->key);
  if (text.empty() || known != state.answers.end()) {
    RunOnUi([job, answer = text.empty() ? std::string() : known->second] { job->done(answer, ""); });
    return;
  }
  if (!AsksGoogle(settings)) {
    if (settings.source == TranslationSource::Automatic) {
      RunOnUi([job] { job->done("", localization::Tr("在中国大陆，请在“翻译服务”里接入自己的大模型")); });
      return;
    }
    RunOnUi([job, settings] {
      TranslateWithModel(settings.model, job->text, job->target, SystemHttp(),
                         [job](const std::string& translated, const std::string& error) {
                           if (error.empty()) Remember(job->key, translated);
                           else LOG_WARN("Translation of {} bytes failed: {}", job->text.size(), error);
                           job->done(translated, error);
                         });
    });
    return;
  }
  const ULONGLONG now = GetTickCount64();
  if (now < state.first_refused_until) {
    job->refused = true;
    RunOnUi([job] {
      AskSecondService(job);
      Finish(job, "");
    });
    return;
  }
  state.last_request = now;
  const std::shared_ptr<Http> http = SharedHttp();
  AskFirstService(job);
  RunLater(FreshConnectionDelay(DecodeUtf8(text).size()), [job, http] {
    if (job->finished || job->first_asked > 1) return;
    LeaveConnections(http);
    AskFirstService(job);
  });
  if (now < state.first_slow_until) {
    AskSecondService(job);
    return;
  }
  // The second service is less careful with line breaks, which the translation of
  // a screenshot depends on. There it is only asked after a failure.
  if (text.find('\n') != std::string::npos) return;
  RunLater(kSecondServiceDelay, [job] {
    if (job->finished) return;
    TheState().first_slow_until = GetTickCount64() + kSlowServiceMemory;
    AskSecondService(job);
  });
}

Picture ReplaceText(const Picture& picture, const std::vector<OcrBlock>& blocks,
                    const std::vector<std::string>& translated) {
  Canvas canvas(picture.width, picture.height);
  if (!canvas.Valid() || picture.Empty()) return picture;
  canvas.Put(picture, 0, 0);
  const auto items = PlaceTranslations(
      {picture.pixels.data(), picture.width, picture.height, true}, blocks, translated,
      [](const std::string& text, double font_size, double max_width) -> TextSize {
        const Rect r = MeasureString(text, font_size, max_width);
        return {r.w, r.h};
      });
  for (const TextPlacement& item : items) canvas.Fill(item.box, item.background);
  gp::Graphics g(canvas.Dc());
  Prepare(g);
  for (const TextPlacement& item : items) {
    // One pixel more than measured, or rounding could wrap the last word.
    PutParagraph(g, item.text,
                 {item.box.x + item.pad, item.box.Center().y - item.text_h / 2.0,
                  item.box.w - 2.0 * item.pad + 1.0, item.text_h + 2.0},
                 item.font_size, item.color);
  }
  g.Flush(gp::FlushIntentionSync);
  return canvas.Take();
}

}  // namespace capture
}  // namespace crossdesk
