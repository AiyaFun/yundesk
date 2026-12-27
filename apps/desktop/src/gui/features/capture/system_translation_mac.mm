#include "features/capture/system_translation_mac.h"

#if defined(__APPLE__)

#import <dispatch/dispatch.h>

#include <memory>
#include <utility>

#include "localization.h"

// Implemented in Swift.
extern "C" {
using YunDeskAnswer = void (*)(void* context, int32_t result, const char* text);
bool YunDeskSystemTranslationAvailable(void);
void YunDeskSystemTranslate(const char* text, const char* target, void* context, YunDeskAnswer answer);
void YunDeskDownloadSystemLanguages(const char* message, void* context, YunDeskAnswer answer);
}

namespace crossdesk {
namespace capture {

namespace {

using Done = std::function<void(SystemTranslationResult, const std::string&)>;

// What waits for an answer. Main thread.
struct Waiting {
  Done done;
  void Answer(SystemTranslationResult result, const std::string& text) {
    if (!done) return;  // gave up already
    const Done answer = std::exchange(done, nullptr);
    answer(result, text);
  }
};

void* Hand(const std::shared_ptr<Waiting>& waiting) { return new std::shared_ptr<Waiting>(waiting); }

// Takes back what was handed through Swift.
void Finish(void* context, int32_t result, const char* text) {
  const std::unique_ptr<std::shared_ptr<Waiting>> waiting(static_cast<std::shared_ptr<Waiting>*>(context));
  const bool known = result >= 0 && result <= static_cast<int32_t>(SystemTranslationResult::Failed);
  (*waiting)->Answer(known ? static_cast<SystemTranslationResult>(result) : SystemTranslationResult::Failed,
                     text ? text : "");
}

}  // namespace

bool SystemTranslationAvailable() { return YunDeskSystemTranslationAvailable(); }

void SystemTranslate(const std::string& text, const std::string& target, Done done) {
  const auto waiting = std::make_shared<Waiting>(Waiting{std::move(done)});
  // The service of the system may not answer at all.
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(20 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    waiting->Answer(SystemTranslationResult::Failed, "");
  });
  YunDeskSystemTranslate(text.c_str(), target.c_str(), Hand(waiting), &Finish);
}

void DownloadSystemLanguages(std::function<void(bool)> done) {
  YunDeskDownloadSystemLanguages(
      localization::Tr("正在准备离线翻译语言，请在系统窗口里点“下载”…").c_str(),
      Hand(std::make_shared<Waiting>(Waiting{[done = std::move(done)](SystemTranslationResult result, const std::string&) {
        done(result == SystemTranslationResult::Done);
      }})),
      &Finish);
}

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__
