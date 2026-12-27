#include "features/capture/translate_common.h"

#include <set>

#include <nlohmann/json.hpp>

#include "localization.h"

namespace crossdesk {
namespace capture {

const std::vector<TranslateLanguage>& TranslateLanguages() {
  static const std::vector<TranslateLanguage> languages = {
      {kAutoLanguage, "自动（中文 ↔ 英文）", "自动"},
      {"zh-CN", "简体中文", "简中"},
      {"zh-TW", "繁體中文", "繁中"},
      {"en", "English", "英"},
      {"ja", "日本語", "日"},
      {"ko", "한국어", "韩"},
      {"ms", "Bahasa Melayu", "马来"},
      {"th", "ไทย", "泰"},
      {"vi", "Tiếng Việt", "越"},
      {"fr", "Français", "法"},
      {"de", "Deutsch", "德"},
      {"es", "Español", "西"},
      {"ru", "Русский", "俄"},
  };
  return languages;
}

int TranslateLanguageIndex(const std::string& code) {
  const auto& languages = TranslateLanguages();
  for (size_t i = 0; i < languages.size(); ++i) {
    if (code == languages[i].code) return static_cast<int>(i);
  }
  return 0;
}

std::string TranslateLanguageName(const std::string& code) {
  for (const auto& language : TranslateLanguages()) {
    if (code == language.code) return localization::Tr(language.name);
  }
  return code;
}

std::u32string DecodeUtf8(const std::string& text) {
  std::u32string result;
  for (size_t i = 0; i < text.size();) {
    const unsigned char lead = static_cast<unsigned char>(text[i]);
    const size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    char32_t c = length == 1 ? lead : lead & (0xFF >> (length + 1));
    bool valid = (lead < 0x80 || lead >= 0xC2) && lead < 0xF5 && i + length <= text.size();
    for (size_t k = 1; valid && k < length; ++k) {
      const unsigned char next = static_cast<unsigned char>(text[i + k]);
      valid = (next & 0xC0) == 0x80;
      c = (c << 6) | (next & 0x3F);
    }
    result.push_back(valid ? c : U'\uFFFD');
    i += valid ? length : 1;
  }
  return result;
}

namespace {

enum class Script { Unknown, Chinese, English, Other };

// Words that say which of the languages without accents it is. A few are enough:
// they are in nearly every sentence.
bool IsEnglishWord(const std::string& word) {
  static const std::set<std::string> words = {
      "the", "and", "is", "are", "was", "to", "of", "in", "it", "you", "for", "with", "that", "this",
      "on", "not", "be", "have", "your", "we", "can", "will", "from", "at", "please", "or", "if", "by"};
  return words.count(word) > 0;
}
bool IsForeignWord(const std::string& word) {
  static const std::set<std::string> words = {
      "le", "la", "les", "des", "une", "est", "et", "du", "que", "pour", "dans", "avec",  // French
      "der", "die", "das", "und", "ist", "nicht", "ein", "eine", "mit", "auf", "zu",      // German
      "el", "los", "las", "una", "es", "por", "con", "para", "del", "como",               // Spanish
      "yang", "dan", "untuk", "dengan", "ini", "itu", "tidak", "anda", "di",              // Malay
      "il", "che", "di", "non", "per", "sono", "um", "uma", "nao", "voce", "com"};        // Italian, Portuguese
  return words.count(word) > 0;
}

Script ScriptOf(const std::string& utf8_text) {
  size_t han = 0;
  size_t other = 0;  // kana, hangul and every other script
  size_t words = 0;  // in Latin letters
  size_t english = 0;
  size_t foreign = 0;
  bool accents = false;
  std::string word;
  const auto end_word = [&] {
    if (word.empty()) return;
    ++words;
    english += IsEnglishWord(word) ? 1 : 0;
    foreign += IsForeignWord(word) ? 1 : 0;
    word.clear();
  };
  for (const char32_t c : DecodeUtf8(utf8_text)) {
    if ((c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z')) {
      word += static_cast<char>(c | 0x20);
      continue;
    }
    if (c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7) {
      accents = true;
      word += '?';
      continue;
    }
    if (!word.empty() && (c == U'\'' || c == 0x2019)) continue;
    end_word();
    if ((c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF)) {
      ++han;
    } else if ((c >= 0x3041 && c <= 0x30FA) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0x370 && c <= 0x1FFF)) {
      ++other;
    }
  }
  end_word();
  // An English word says about as much as two Chinese characters. Counting letters
  // instead would take a Chinese sentence with a long product name for English.
  const size_t total = han + other + 2 * words;
  if (total == 0) return Script::Unknown;
  // Japanese text mixes in Han characters; that does not make it Chinese.
  if (other * 5 >= total) return Script::Other;
  if (static_cast<double>(han) / total >= 0.25) return Script::Chinese;
  return foreign > english || (accents && english == 0) ? Script::Other : Script::English;
}

}  // namespace

std::string DetectDefaultTargetLanguage(const std::string& utf8_text) {
  return ScriptOf(utf8_text) == Script::Chinese ? "en" : "zh-CN";
}

std::string ResolveTargetLanguage(const std::string& preferred, const std::string& utf8_text) {
  if (preferred == kAutoLanguage) return DetectDefaultTargetLanguage(utf8_text);
  // Text that is in the chosen language already is wanted in the other one. So nobody
  // has to switch between Chinese and English.
  const Script script = ScriptOf(utf8_text);
  if (preferred == "zh-CN" && script == Script::Chinese) return "en";
  if (preferred == "en" && script == Script::English) return "zh-CN";
  return preferred;
}

std::string EscapeQuery(const std::string& text) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string result;
  result.reserve(text.size() * 3);
  for (const char c : text) {
    const unsigned char b = static_cast<unsigned char>(c);
    if ((b >= '0' && b <= '9') || (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || b == '-' ||
        b == '_' || b == '.' || b == '~') {
      result += c;
    } else {
      result += '%';
      result += kHex[b >> 4];
      result += kHex[b & 15];
    }
  }
  return result;
}

// [[["translated chunk","original",...], ...], null, "en", ...]
std::string ParseGoogleTranslation(const std::string& json) {
  const auto root = nlohmann::json::parse(json, nullptr, false);
  if (!root.is_array() || root.empty() || !root[0].is_array()) return {};
  std::string text;
  for (const auto& chunk : root[0]) {
    if (chunk.is_array() && !chunk.empty() && chunk[0].is_string()) {
      text += chunk[0].get<std::string>();
    }
  }
  return text;
}

// {"responseData":{"translatedText":"..."},"responseStatus":200}. Failures, such
// as a used-up quota, are HTTP 200 as well, with the message as translation; only
// responseStatus tells. It is a number, or a string in some failures.
std::string ParseMyMemoryTranslation(const std::string& json) {
  const auto root = nlohmann::json::parse(json, nullptr, false);
  if (!root.is_object() || !root.contains("responseStatus") || !root.contains("responseData")) {
    return {};
  }
  const auto& status = root["responseStatus"];
  const bool ok = (status.is_number() && status.get<double>() == 200.0) ||
                  (status.is_string() && status.get<std::string>() == "200");
  const auto& data = root["responseData"];
  if (!ok || !data.is_object() || !data.contains("translatedText") ||
      !data["translatedText"].is_string()) {
    return {};
  }
  return data["translatedText"].get<std::string>();
}

std::vector<std::string> SplitTranslatedLines(const std::string& text, size_t count) {
  std::vector<std::string> lines;
  for (size_t begin = 0; begin <= text.size() && lines.size() < count;) {
    size_t end = text.find('\n', begin);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(begin, end - begin);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    lines.push_back(std::move(line));
    begin = end + 1;
  }
  lines.resize(count);
  return lines;
}

}  // namespace capture
}  // namespace crossdesk
