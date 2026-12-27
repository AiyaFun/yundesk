// Release builds define NDEBUG; the checks below must run regardless.
#undef NDEBUG
#include <cassert>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "features/capture/model_translation.h"
#include "localization.h"

using namespace crossdesk::capture;

namespace {

HttpAnswer Says(const std::string& content, const std::string& reason = "stop") {
  const nlohmann::json body = {{"choices", {{{"finish_reason", reason}, {"message", {{"content", content}}}}}}};
  return {200, body.dump(), ""};
}

void TestAddress() {
  const auto chat = [](const std::string& typed) { return ModelAddress(typed, "chat/completions"); };
  assert(chat("https://api.deepseek.com") == "https://api.deepseek.com/v1/chat/completions");
  assert(chat(" api.openai.com/v1/ ") == "https://api.openai.com/v1/chat/completions");
  assert(chat("https://ark.cn-beijing.volces.com/api/v3") == "https://ark.cn-beijing.volces.com/api/v3/chat/completions");
  assert(chat("https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions") ==
         "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions");
  assert(ModelAddress("https://a.b/v1/chat/completions", "models") == "https://a.b/v1/models");
  // Without encryption only nearby.
  assert(chat("localhost:11434") == "http://localhost:11434/v1/chat/completions");
  assert(chat("http://192.168.1.20:11434/v1") == "http://192.168.1.20:11434/v1/chat/completions");
  assert(chat("http://172.20.0.3") == "http://172.20.0.3/v1/chat/completions");
  assert(chat("http://[::1]:8080") == "http://[::1]:8080/v1/chat/completions");
  std::string problem;
  for (const char* bad : {"", "  ", "http://api.deepseek.com", "http://172.32.0.1", "http://192.168.1.20.evil.com",
                          "http://localhost.evil.com", "ftp://a.b", "https://", "https://a.b/v1?key=1",
                          "https://user@a.b", "https://a b.c", "http://10.0.0.1.5", "http://1270.0.0.1"}) {
    problem.clear();
    assert(ModelAddress(bad, "models", &problem).empty() && !problem.empty());
  }
}

void TestSplitting() {
  assert(SplitForModel("").empty() && SplitForModel("\n \n").empty());
  const auto parts = SplitForModel("one\n\n  two  \n");
  assert(parts.size() == 1 && parts[0].size() == 2 && parts[0][1].line == 2 && parts[0][1].text == "two");
  std::string page;
  for (int i = 0; i < 100; ++i) page += "line " + std::to_string(i) + "\n";
  size_t count = 0;
  for (const auto& part : SplitForModel(page)) {
    assert(part.size() <= 24);
    for (const auto& line : part) assert(line.line == count && line.text == "line " + std::to_string(count)), ++count;
  }
  assert(count == 100);
  const auto body = nlohmann::json::parse(ModelRequestBody("m", parts[0], "zh-CN"));
  assert(body["model"] == "m" && body["messages"][1]["content"] == "[1] one\n[2] two\n");
  assert(body["messages"][0]["content"].get<std::string>().find("Simplified Chinese") != std::string::npos);
}

void TestAnswers() {
  const std::vector<NumberedLine> asked = {{0, "one"}, {2, "two"}, {3, "three"}};
  const auto read = [&](const HttpAnswer& answer, std::string* why = nullptr) {
    std::vector<std::string> lines;
    std::string error;
    const bool good = ParseModelAnswer(answer, asked, lines, error);
    assert(good == error.empty());
    if (why) *why = error;
    return lines;
  };
  using Lines = std::vector<std::string>;
  assert(read(Says("[1] 一\n[2] 二\n[3] 三")) == (Lines{"一", "", "二", "三"}));
  assert(read(Says("<think>[1] no</think>\n[3] 三\n\n[1] 一\n[2] 二\n还有")) == (Lines{"一", "", "二 还有", "三"}));
  assert(read(Says("一\n二\n三")) == (Lines{"一", "", "二", "三"}));      // without numbers
  assert(read(Says("[1] 一\n[3] 三")) == (Lines{"一", "", "two", "三"}));  // one is missing
  std::string why;
  assert(read(Says("Sure!"), &why).empty() && !why.empty());
  assert(read(Says("[1] 一\n[2] 二", "length"), &why).empty() && why == "文字太长，大模型没有译完");
  assert(read(Says("[1] 一\n[2] 二\n[3] 三", "content_filter"), &why).empty() && why == "大模型拒绝翻译这段文字");
  for (const char* body : {"", "[]", "{}", R"({"choices":[]})", R"({"choices":[{"message":{"content":null}}]})", "<html>"}) {
    assert(read({200, body, ""}, &why).empty() && !why.empty());
  }
  read({401, R"({"error":{"message":"bad key"}})", ""}, &why);
  assert(why == "大模型的 API Key 不正确，或没有权限 (bad key)");
  read({0, "", "timeout"}, &why);
  assert(why == "连接不上大模型：timeout");
  for (const int status : {402, 404, 429, 500, 302}) read({status, "x", ""}, &why), assert(!why.empty());
}

void TestWholeTranslation() {
  std::vector<std::pair<HttpRequest, std::function<void(const HttpAnswer&)>>> waiting;
  const HttpCall http = [&](const HttpRequest& request, std::function<void(const HttpAnswer&)> answer) {
    waiting.emplace_back(request, std::move(answer));
  };
  const auto reply = [&](size_t index) {
    const auto [request, answer] = waiting[index];
    waiting.erase(waiting.begin() + static_cast<long>(index));
    const auto text = nlohmann::json::parse(request.body)["messages"][1]["content"].get<std::string>();
    std::string back;
    for (size_t i = 0; i < text.size(); ++i) back += text[i] == 'l' ? 'L' : text[i];
    answer(Says(back));
  };
  std::string page;
  std::string expected;
  for (int i = 0; i < 150; ++i) {
    page += (i ? "\n" : "") + (i % 10 == 5 ? std::string() : "line " + std::to_string(i));
    expected += (i ? "\n" : "") + (i % 10 == 5 ? std::string() : "Line " + std::to_string(i));
  }
  int calls = 0;
  std::string result;
  std::string error;
  const ModelTranslated done = [&](const std::string& text, const std::string& problem) {
    ++calls;
    result = text;
    error = problem;
  };
  const ModelService service{"https://a.b", " key ", " m "};
  TranslateWithModel(service, page, "en", http, done);
  assert(waiting.size() == 4 && calls == 0);  // not all at once
  assert(waiting[0].first.url == "https://a.b/v1/chat/completions" && waiting[0].first.method == "POST");
  assert(waiting[0].first.headers[0].second == "Bearer key");
  assert(nlohmann::json::parse(waiting[0].first.body)["model"] == "m");
  while (!waiting.empty()) reply(waiting.size() - 1);  // in any order
  assert(calls == 1 && error.empty() && result == expected);

  // The first problem ends it; later answers change nothing.
  calls = 0;
  TranslateWithModel(service, page, "en", http, done);
  const auto failing = waiting[1].second;
  waiting.erase(waiting.begin() + 1);
  failing({429, "", ""});
  assert(calls == 1 && !error.empty() && result.empty());
  while (!waiting.empty()) reply(0);
  assert(calls == 1 && waiting.empty());

  // Nothing is sent without an address or a model.
  calls = 0;
  TranslateWithModel({"", "k", "m"}, "a", "en", http, done);
  TranslateWithModel({"https://a.b", "k", ""}, "a", "en", http, done);
  TranslateWithModel({"http://a.b", "k", "m"}, "a", "en", http, done);
  assert(calls == 3 && waiting.empty() && !error.empty());
  TranslateWithModel(service, "\n", "en", http, done);
  assert(calls == 4 && error.empty() && result == "\n");
}

void TestModels() {
  std::vector<std::string> models;
  std::string error;
  HttpRequest sent;
  HttpAnswer answer{200, R"({"data":[{"id":"b"},{"id":"a"},{"x":1}]})", ""};
  const HttpCall http = [&](const HttpRequest& request, std::function<void(const HttpAnswer&)> done) {
    sent = request;
    done(answer);
  };
  const auto list = [&](const ModelService& service) {
    ListModels(service, http, [&](const std::vector<std::string>& found, const std::string& problem) {
      models = found;
      error = problem;
    });
  };
  list({"localhost:11434", "", ""});
  assert(models == (std::vector<std::string>{"a", "b"}) && error.empty());
  assert(sent.url == "http://localhost:11434/v1/models" && sent.method == "GET" && sent.headers.size() == 1);
  answer = {404, "", ""};
  list({"https://a.b", "k", ""});
  assert(models.empty() && !error.empty());
}

void TestNames() {
  for (const auto source : {TranslationSource::Automatic, TranslationSource::Model, TranslationSource::Google}) {
    assert(ParseTranslationSource(TranslationSourceName(source)) == source);
  }
  assert(ParseTranslationSource("") == TranslationSource::Automatic);
}

}  // namespace

int main() {
  crossdesk::localization::CurrentLanguage() = 0;
  TestAddress();
  TestSplitting();
  TestAnswers();
  TestWholeTranslation();
  TestModels();
  TestNames();
  std::cout << "model translation test PASSED!\n";
  return 0;
}
