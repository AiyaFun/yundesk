#ifndef CROSSDESK_COMMON_FILESYSTEM_UTF8_H_
#define CROSSDESK_COMMON_FILESYSTEM_UTF8_H_

#include <filesystem>
#include <string>
#include <string_view>

namespace crossdesk {

inline std::filesystem::path PathFromUtf8(std::string_view value) {
#if defined(__cpp_char8_t)
  const auto *begin = reinterpret_cast<const char8_t *>(value.data());
  return std::filesystem::path(std::u8string(begin, begin + value.size()));
#else
  return std::filesystem::u8path(value.begin(), value.end());
#endif
}

inline std::string PathUtf8(const std::filesystem::path &value) {
#if defined(__cpp_char8_t)
  const auto u8 = value.u8string();
  return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
#else
  return value.u8string();
#endif
}

} // namespace crossdesk

#endif // CROSSDESK_COMMON_FILESYSTEM_UTF8_H_
