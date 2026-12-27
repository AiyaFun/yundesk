#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_PATHS_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_PATHS_H_

#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>

#include "filesystem_utf8.h"

namespace crossdesk {
namespace capture {

// "<dir>/<prefix>_YYYYmmdd_HHMMSS.<ext>", with "-2", "-3", ... appended when
// the name is taken, so two captures within one second do not overwrite each
// other.
inline std::string MakeCapturePath(const std::string& dir, const std::string& prefix,
                                   const std::string& ext) {
  const std::time_t now =
      std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm local{};
#if defined(_WIN32)
  localtime_s(&local, &now);
#else
  localtime_r(&now, &local);
#endif
  std::ostringstream stem;
  stem << dir << "/" << prefix << "_" << std::put_time(&local, "%Y%m%d_%H%M%S");
  std::string path = stem.str() + "." + ext;
  std::error_code error;
  for (int n = 2; n < 1000 && std::filesystem::exists(PathFromUtf8(path), error); ++n) {
    path = stem.str() + "-" + std::to_string(n) + "." + ext;
  }
  return path;
}

// "<path without extension><suffix>.<ext>" next to an existing file, numbered in
// the same way when the name is taken.
inline std::string MakeSiblingPath(const std::string& path, const std::string& suffix,
                                   const std::string& ext) {
  const size_t slash = path.find_last_of('/');
  const size_t dot = path.find_last_of('.');
  const bool has_ext = dot != std::string::npos && (slash == std::string::npos || dot > slash + 1);
  const std::string stem = (has_ext ? path.substr(0, dot) : path) + suffix;
  std::string result = stem + "." + ext;
  std::error_code error;
  for (int n = 2; n < 1000 && std::filesystem::exists(PathFromUtf8(result), error); ++n) {
    result = stem + "-" + std::to_string(n) + "." + ext;
  }
  return result;
}

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_PATHS_H_
