// Before windows.h, which defines macros that clash with these headers.
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

#include "platform/windows/capture/recognize_text.h"

#include <algorithm>
#include <cmath>
#include <thread>
#include <utility>

#include "localization.h"
#include "rd_log.h"

namespace crossdesk {
namespace capture {

namespace {

namespace ocr = winrt::Windows::Media::Ocr;
namespace imaging = winrt::Windows::Graphics::Imaging;
using localization::Tr;

// The languages of the user first, then any that is installed, Chinese before
// others: it reads Latin letters as well.
ocr::OcrEngine MakeEngine() {
  for (const wchar_t* tag : {L"zh-Hans-CN", L"zh-Hans", L"zh-Hant-TW", L"zh-Hant"}) {
    const winrt::Windows::Globalization::Language language(tag);
    if (ocr::OcrEngine::IsLanguageSupported(language)) {
      if (const auto engine = ocr::OcrEngine::TryCreateFromLanguage(language)) return engine;
    }
  }
  if (const auto engine = ocr::OcrEngine::TryCreateFromUserProfileLanguages()) return engine;
  for (const auto& language : ocr::OcrEngine::AvailableRecognizerLanguages()) {
    if (const auto engine = ocr::OcrEngine::TryCreateFromLanguage(language)) return engine;
  }
  return nullptr;
}

Picture Resize(const Picture& picture, double factor) {
  if (std::abs(factor - 1.0) < 0.01) return picture;
  Canvas source(picture.width, picture.height);
  Canvas target(static_cast<int>(picture.width * factor), static_cast<int>(picture.height * factor));
  if (!source.Valid() || !target.Valid()) return picture;
  source.Put(picture, 0, 0);
  SetStretchBltMode(target.Dc(), HALFTONE);
  SetBrushOrgEx(target.Dc(), 0, 0, nullptr);
  StretchBlt(target.Dc(), 0, 0, target.Width(), target.Height(), source.Dc(), 0, 0, source.Width(),
             source.Height(), SRCCOPY);
  return target.Take();
}

void ReadTile(const ocr::OcrEngine& engine, const Picture& picture, const OcrTile& tile,
              std::vector<OcrBlock>& lines) {
  Picture part = CropPicture(picture, 0, tile.top, picture.width, tile.height);
  if (part.Empty()) return;
  // Small text is read much better when it is enlarged first, and the recognizer
  // needs about 40 pixels in both directions. It refuses pictures above its limit.
  const double limit = ocr::OcrEngine::MaxImageDimension();
  const double wanted = std::min(part.width, part.height) < 40 ? 4.0 : 2.0;
  part = Resize(part, std::min(wanted, limit / std::max(part.width, part.height)));

  const auto buffer = winrt::Windows::Storage::Streams::Buffer(static_cast<uint32_t>(part.pixels.size()));
  std::copy(part.pixels.begin(), part.pixels.end(), buffer.data());
  buffer.Length(static_cast<uint32_t>(part.pixels.size()));
  const auto bitmap = imaging::SoftwareBitmap::CreateCopyFromBuffer(
      buffer, imaging::BitmapPixelFormat::Bgra8, part.width, part.height,
      imaging::BitmapAlphaMode::Premultiplied);
  const ocr::OcrResult result = engine.RecognizeAsync(bitmap).get();

  const double w = part.width;
  const double scale = static_cast<double>(tile.height) / part.height / picture.height;
  for (const auto& line : result.Lines()) {
    std::vector<OcrBlock> words;
    for (const auto& word : line.Words()) {
      const auto box = word.BoundingRect();
      OcrBlock block;
      block.text = winrt::to_string(word.Text());
      block.x = box.X / w;
      block.w = box.Width / w;
      block.y = static_cast<double>(tile.top) / picture.height + box.Y * scale;
      block.h = box.Height * scale;
      words.push_back(std::move(block));
    }
    OcrBlock joined = JoinWords(words);
    const double center = (joined.y + joined.h / 2.0) * picture.height;
    if (joined.text.empty() || center < tile.own_top || center >= tile.own_bottom) continue;
    lines.push_back(std::move(joined));
  }
}

}  // namespace

void RecognizeText(Picture picture,
                   std::function<void(std::vector<OcrBlock> lines, const std::string& text,
                                      const std::string& error)>
                       done) {
  // A thread of its own: waiting for WinRT results is not allowed on the UI thread.
  std::thread([picture = std::move(picture), done = std::move(done)]() mutable {
    std::vector<OcrBlock> lines;
    std::string error;
    try {
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
      const ocr::OcrEngine engine = MakeEngine();
      if (!engine) {
        error = Tr("系统没有安装文字识别，请在 Windows 设置 → 时间和语言 → 语言 中添加“光学字符识别”");
      } else {
        for (const OcrTile& tile : SplitForOcr(picture.width, picture.height)) {
          ReadTile(engine, picture, tile, lines);
        }
      }
    } catch (const winrt::hresult_error& e) {
      LOG_WARN("Text recognition failed: {:#x}", static_cast<uint32_t>(e.code().value));
      if (lines.empty()) error = Tr("文字识别失败，请重试");
    }
    const std::string text = ArrangeOcrBlocks(lines);
    RunOnUi([lines = std::move(lines), text, error, done = std::move(done)]() mutable {
      done(std::move(lines), text, error);
    });
    winrt::uninit_apartment();
  }).detach();
}

}  // namespace capture
}  // namespace crossdesk
