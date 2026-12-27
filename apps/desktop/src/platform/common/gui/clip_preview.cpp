// Windows and Linux: what stb_image can read. Videos show their name and size.
#include "features/clipboard/clip_preview.h"

#include <algorithm>
#include <fstream>
#include <memory>
#include <vector>

#include "stb_image.h"
#include "stb_image_write.h"

namespace crossdesk {
namespace {
constexpr int kEdge = 320;
constexpr size_t kMaxThumbnail = 32 * 1024;
constexpr uintmax_t kMaxFile = 64u << 20;
}  // namespace

clipsync::Preview PreviewImage(const std::string& bytes) {
  clipsync::Preview preview;
  if (bytes.empty() || bytes.size() > kMaxFile) return preview;
  const auto* data = reinterpret_cast<const stbi_uc*>(bytes.data());
  const int size = static_cast<int>(bytes.size());
  int width = 0, height = 0, channels = 0;
  if (!stbi_info_from_memory(data, size, &width, &height, &channels) || width <= 0 ||
      height <= 0 || int64_t(width) * height > 100'000'000)
    return preview;
  const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
      stbi_load_from_memory(data, size, &width, &height, &channels, 3), stbi_image_free);
  if (!pixels) return preview;
  // Every pixel of the small picture is the average of those it stands for.
  const int step = std::max(1, (std::max(width, height) + kEdge - 1) / kEdge);
  const int small_width = std::max(1, width / step), small_height = std::max(1, height / step);
  std::vector<unsigned char> small(static_cast<size_t>(small_width) * small_height * 3);
  for (int y = 0; y < small_height; ++y)
    for (int x = 0; x < small_width; ++x) {
      unsigned sum[3] = {}, count = 0;
      for (int dy = 0; dy < step && y * step + dy < height; ++dy)
        for (int dx = 0; dx < step && x * step + dx < width; ++dx, ++count)
          for (int c = 0; c < 3; ++c)
            sum[c] += pixels.get()[(static_cast<size_t>(y * step + dy) * width + x * step + dx) * 3 + c];
      for (int c = 0; c < 3; ++c)
        small[(static_cast<size_t>(y) * small_width + x) * 3 + c] =
            static_cast<unsigned char>(sum[c] / std::max(1u, count));
    }
  preview.width = static_cast<uint32_t>(width);
  preview.height = static_cast<uint32_t>(height);
  for (const int quality : {75, 50, 25}) {
    std::string jpeg;
    stbi_write_jpg_to_func(
        [](void* out, void* part, int part_size) {
          static_cast<std::string*>(out)->append(static_cast<const char*>(part),
                                                 static_cast<size_t>(part_size));
        },
        &jpeg, small_width, small_height, 3, small.data(), quality);
    if (jpeg.empty() || jpeg.size() > kMaxThumbnail) continue;
    preview.thumbnail = std::move(jpeg);
    break;
  }
  return preview;
}

clipsync::Preview PreviewFile(const std::filesystem::path& path) {
  auto extension = path.extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return static_cast<char>(c < 128 ? std::tolower(c) : c); });
  if (extension != ".png" && extension != ".jpg" && extension != ".jpeg" && extension != ".gif" &&
      extension != ".bmp")
    return {};
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec || size > kMaxFile) return {};
  std::ifstream input(path, std::ios::binary);
  std::string bytes(static_cast<size_t>(size), '\0');
  input.read(bytes.data(), static_cast<std::streamsize>(size));
  return input ? PreviewImage(bytes) : clipsync::Preview{};
}

void CompactImage(std::string&, std::string&) {}

}  // namespace crossdesk
