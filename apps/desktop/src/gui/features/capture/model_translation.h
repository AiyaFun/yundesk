#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_MODEL_TRANSLATION_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_MODEL_TRANSLATION_H_

#include <functional>
#include <string>
#include <utility>
#include <vector>

// Translation with a language model that the user has brought along: any service with
// the interface of OpenAI, or a program such as Ollama on the own computer. Without
// anything of the system, so that it can be tested; the platform sends the requests.
namespace crossdesk {
namespace capture {

struct ModelService {
  std::string url;    // as typed, such as https://api.deepseek.com
  std::string key;    // may be empty for a program on this computer
  std::string model;
};

enum class TranslationSource {
  Automatic,  // what works in the region of the user
  Model,      // ModelService
  Google,
};
struct TranslationSettings {
  TranslationSource source = TranslationSource::Automatic;
  ModelService model;
};
const char* TranslationSourceName(TranslationSource source);  // for the configuration
TranslationSource ParseTranslationSource(const std::string& name);

struct HttpRequest {
  std::string method;
  std::string url;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  int timeout_seconds = 60;
};
struct HttpAnswer {
  int status = 0;     // 0 if there was no answer
  std::string body;
  std::string error;  // of the system, when there was no answer
};
// Sends a request without following redirections, which would hand the key to somebody
// else. The answer comes on the thread that asked, later.
using HttpCall = std::function<void(const HttpRequest&, std::function<void(const HttpAnswer&)>)>;

// The address of a function of the service ("chat/completions" or "models"). Takes what
// services print in their documents: with or without the version, or the whole address.
// Empty with a reason in `problem` when it cannot be used.
std::string ModelAddress(const std::string& typed, const std::string& function, std::string* problem = nullptr);

using ModelTranslated = std::function<void(const std::string& translated, const std::string& error)>;
// `target` is a code of TranslateLanguages(). Lines stay lines. `done` is called once.
void TranslateWithModel(const ModelService& service, const std::string& text, const std::string& target,
                        const HttpCall& http, ModelTranslated done);
// Names of the models the service offers, for choosing one.
void ListModels(const ModelService& service, const HttpCall& http,
                std::function<void(const std::vector<std::string>& models, const std::string& error)> done);

// Parts, for the tests.
struct NumberedLine {
  size_t line = 0;
  std::string text;
};
std::vector<std::vector<NumberedLine>> SplitForModel(const std::string& text);
std::string ModelRequestBody(const std::string& model, const std::vector<NumberedLine>& lines,
                             const std::string& target);
// Fills `lines` by number. False, with a reason, when the answer is of no use.
bool ParseModelAnswer(const HttpAnswer& answer, const std::vector<NumberedLine>& asked,
                      std::vector<std::string>& lines, std::string& error);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_MODEL_TRANSLATION_H_
