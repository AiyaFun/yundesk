#include "clipboard.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include "platform/clipboard_backend.h"
#include "rd_log.h"
#include "filesystem_utf8.h"
#include "stb_image.h"
#include "stb_image_write.h"

namespace crossdesk {
namespace {

HWND g_clipboard_window = nullptr;
constexpr const char* kClipboardWindowClass = "CrossDeskClipboardMonitor";

// Clipboard history, office suites and browsers open the clipboard for a few
// milliseconds after every copy. Failing at once would lose the value.
bool OpenClipboardWithRetry(HWND owner) {
  for (int attempt = 0; attempt < 8; ++attempt) {
    if (attempt) Sleep(5);
    if (OpenClipboard(owner)) return true;
  }
  return false;
}

// SetClipboardData fails after EmptyClipboard() without an owner window
// created on the calling thread.
HWND ClipboardOwner() {
  thread_local HWND owner = CreateWindowExW(
      0, L"STATIC", L"CrossDesk file clipboard",
      0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
  return owner;
}

LRESULT CALLBACK ClipboardWindowProc(HWND window, UINT message, WPARAM wparam,
                                     LPARAM lparam) {
  if (message == WM_CLIPBOARDUPDATE) {
    platform::HandleClipboardChange();
    return 0;
  }
  return DefWindowProc(window, message, wparam, lparam);
}

}  // namespace

std::string Clipboard::GetText() {
  if (!OpenClipboardWithRetry(nullptr)) {
    LOG_ERROR("Clipboard::GetText: failed to open clipboard");
    return {};
  }

  std::string result;
  HANDLE data = GetClipboardData(CF_UNICODETEXT);
  if (data) {
    const wchar_t* text = static_cast<const wchar_t*>(GlobalLock(data));
    if (text) {
      const int size =
          WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
      if (size > 1) {
        result.resize(static_cast<size_t>(size));
        WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size,
                            nullptr, nullptr);
        result.resize(static_cast<size_t>(size - 1));
      }
      GlobalUnlock(data);
    }
  }
  CloseClipboard();
  return result;
}

bool Clipboard::SetText(const std::string& text) {
  const HWND owner = ClipboardOwner();
  if (!owner || !OpenClipboardWithRetry(owner)) {
    LOG_ERROR("Clipboard::SetText: failed to open clipboard");
    return false;
  }
  if (!EmptyClipboard()) {
    LOG_ERROR("Clipboard::SetText: failed to empty clipboard");
    CloseClipboard();
    return false;
  }

  const int size =
      MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
  HGLOBAL memory =
      size > 0 ? GlobalAlloc(GMEM_MOVEABLE, size * sizeof(wchar_t)) : nullptr;
  if (!memory) {
    LOG_ERROR("Clipboard::SetText: failed to allocate memory");
    CloseClipboard();
    return false;
  }

  wchar_t* output = static_cast<wchar_t*>(GlobalLock(memory));
  if (!output) {
    GlobalFree(memory);
    CloseClipboard();
    return false;
  }
  MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, output, size);
  GlobalUnlock(memory);
  if (!SetClipboardData(CF_UNICODETEXT, memory)) {
    GlobalFree(memory);
    CloseClipboard();
    return false;
  }
  CloseClipboard();
  return true;
}

bool Clipboard::HasText() {
  return IsClipboardFormatAvailable(CF_UNICODETEXT) ||
         IsClipboardFormatAvailable(CF_TEXT);
}

namespace {

std::string EncodeBase64(const uint8_t* data, size_t len) {
  static constexpr char kTable[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  for (size_t i = 0; i < len; i += 3) {
    const uint32_t b0 = data[i];
    const uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0;
    const uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0;
    const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
    out.push_back(kTable[(triple >> 18) & 0x3F]);
    out.push_back(kTable[(triple >> 12) & 0x3F]);
    out.push_back((i + 1 < len) ? kTable[(triple >> 6) & 0x3F] : '=');
    out.push_back((i + 2 < len) ? kTable[triple & 0x3F] : '=');
  }
  return out;
}

std::vector<uint8_t> DecodeBase64(const std::string& in) {
  static constexpr int8_t kDec[256] = {
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
      52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
      -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
      15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
      -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
      41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
  };
  std::vector<uint8_t> out;
  out.reserve((in.size() * 3) / 4);
  int val = 0;
  int valb = -8;
  for (unsigned char c : in) {
    if (c == '=') break;
    const int d = kDec[c];
    if (d == -1) continue;
    val = (val << 6) + d;
    valb += 6;
    if (valb >= 0) {
      out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
      valb -= 8;
    }
  }
  return out;
}

void StbWriteToVector(void* context, void* data, int size) {
  if (!context || !data || size <= 0) return;
  auto* buf = static_cast<std::vector<uint8_t>*>(context);
  const auto* bytes = static_cast<const uint8_t*>(data);
  buf->insert(buf->end(), bytes, bytes + size);
}

uint32_t MaskShift(uint32_t mask) {
  if (mask == 0) return 0;
  uint32_t shift = 0;
  while ((mask & 1u) == 0u) {
    mask >>= 1;
    ++shift;
  }
  return shift;
}

uint8_t ExtractChannel(uint32_t pixel, uint32_t mask, uint32_t shift) {
  if (mask == 0) return 0;
  const uint32_t max_val = mask >> shift;
  if (max_val == 0) return 0;
  const uint32_t v = (pixel & mask) >> shift;
  return static_cast<uint8_t>((v * 255u + max_val / 2u) / max_val);
}

bool DibToRgba(const uint8_t* dib, size_t dib_size,
               int& out_w, int& out_h, std::vector<uint8_t>& out_rgba) {
  if (!dib || dib_size < sizeof(BITMAPINFOHEADER)) return false;
  BITMAPINFOHEADER hdr{};
  std::memcpy(&hdr, dib, sizeof(BITMAPINFOHEADER));
  if (hdr.biSize < sizeof(BITMAPINFOHEADER) || hdr.biSize > dib_size) return false;
  if (hdr.biWidth <= 0 || hdr.biHeight == 0) return false;
  if (hdr.biWidth > 8192 || std::abs(hdr.biHeight) > 8192) return false;
  if (hdr.biBitCount != 24 && hdr.biBitCount != 32) return false;
  if (hdr.biCompression != BI_RGB && hdr.biCompression != BI_BITFIELDS) return false;

  const int w = static_cast<int>(hdr.biWidth);
  const bool top_down = hdr.biHeight < 0;
  const int h = top_down ? static_cast<int>(-hdr.biHeight) : static_cast<int>(hdr.biHeight);

  size_t pixel_offset = hdr.biSize;
  uint32_t r_mask = 0x00FF0000u, g_mask = 0x0000FF00u, b_mask = 0x000000FFu, a_mask = 0xFF000000u;
  if (hdr.biCompression == BI_BITFIELDS) {
    if (hdr.biSize >= sizeof(BITMAPV4HEADER)) {
      BITMAPV4HEADER v4{};
      std::memcpy(&v4, dib, sizeof(BITMAPV4HEADER));
      r_mask = v4.bV4RedMask;
      g_mask = v4.bV4GreenMask;
      b_mask = v4.bV4BlueMask;
      a_mask = v4.bV4AlphaMask;
    } else if (hdr.biSize + 12 <= dib_size) {
      std::memcpy(&r_mask, dib + hdr.biSize, 4);
      std::memcpy(&g_mask, dib + hdr.biSize + 4, 4);
      std::memcpy(&b_mask, dib + hdr.biSize + 8, 4);
      a_mask = 0;
      pixel_offset += 12;
    } else {
      return false;
    }
  }
  if (hdr.biClrUsed > 0) {
    pixel_offset += static_cast<size_t>(hdr.biClrUsed) * sizeof(RGBQUAD);
  }

  const size_t stride = ((static_cast<size_t>(w) * hdr.biBitCount + 31u) / 32u) * 4u;
  if (pixel_offset + stride * static_cast<size_t>(h) > dib_size) return false;

  const uint8_t* pixels = dib + pixel_offset;
  out_w = w;
  out_h = h;
  out_rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);

  const uint32_t r_shift = MaskShift(r_mask);
  const uint32_t g_shift = MaskShift(g_mask);
  const uint32_t b_shift = MaskShift(b_mask);
  const uint32_t a_shift = MaskShift(a_mask);

  bool any_alpha_nonzero = false;
  for (int y = 0; y < h; ++y) {
    const int src_y = top_down ? y : (h - 1 - y);
    const uint8_t* src = pixels + static_cast<size_t>(src_y) * stride;
    uint8_t* dst = out_rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
    if (hdr.biBitCount == 24) {
      for (int x = 0; x < w; ++x) {
        dst[x * 4 + 0] = src[x * 3 + 2];
        dst[x * 4 + 1] = src[x * 3 + 1];
        dst[x * 4 + 2] = src[x * 3 + 0];
        dst[x * 4 + 3] = 255;
      }
      any_alpha_nonzero = true;
    } else if (hdr.biCompression == BI_BITFIELDS) {
      for (int x = 0; x < w; ++x) {
        uint32_t px = 0;
        std::memcpy(&px, src + x * 4, 4);
        dst[x * 4 + 0] = ExtractChannel(px, r_mask, r_shift);
        dst[x * 4 + 1] = ExtractChannel(px, g_mask, g_shift);
        dst[x * 4 + 2] = ExtractChannel(px, b_mask, b_shift);
        const uint8_t a = a_mask ? ExtractChannel(px, a_mask, a_shift) : 255;
        dst[x * 4 + 3] = a;
        if (a != 0) any_alpha_nonzero = true;
      }
    } else {
      for (int x = 0; x < w; ++x) {
        dst[x * 4 + 0] = src[x * 4 + 2];
        dst[x * 4 + 1] = src[x * 4 + 1];
        dst[x * 4 + 2] = src[x * 4 + 0];
        const uint8_t a = src[x * 4 + 3];
        dst[x * 4 + 3] = a;
        if (a != 0) any_alpha_nonzero = true;
      }
    }
  }
  // Many Windows apps leave alpha=0 in 32-bit BI_RGB DIBs (opaque RGBX).
  if (!any_alpha_nonzero) {
    for (size_t i = 3; i < out_rgba.size(); i += 4) out_rgba[i] = 255;
  }
  return true;
}

std::string TrimAsciiWhitespace(std::string s) {
  const auto is_ws = [](unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
  };
  size_t start = 0;
  while (start < s.size() && is_ws(static_cast<unsigned char>(s[start]))) ++start;
  size_t end = s.size();
  while (end > start && is_ws(static_cast<unsigned char>(s[end - 1]))) --end;
  return s.substr(start, end - start);
}

bool IsImagePlaceholderText(const std::string& raw) {
  std::string s = TrimAsciiWhitespace(raw);
  if (s.empty()) return true;
  // Strip UTF-8 U+FFFC (Object Replacement Character: EF BF BC) used by IM apps.
  const std::string kObjRepl = "\xEF\xBF\xBC";
  for (size_t pos = 0; (pos = s.find(kObjRepl, pos)) != std::string::npos;) {
    s.erase(pos, kObjRepl.size());
  }
  s = TrimAsciiWhitespace(std::move(s));
  if (s.empty()) return true;
  static const char* const kPlaceholders[] = {
      "[图片]",     "[Image]",   "[image]",   "[图片消息]",
      "[动画表情]", "[表情]",    "[Sticker]", "[sticker]",
      "[Photo]",    "[photo]",   "[截图]"};
  for (const char* ph : kPlaceholders) {
    if (s == ph) return true;
  }
  static const std::string_view kPrefixes[] = {
      "\x01YUNDESK_IMG_PNG:", "YUNDESK_IMG_PNG:", "data:image/",
      "<img",                 "<IMG",             "<meta",
      "file:///",             "iVBORw0KGgo",      "/9j/4AAQ"};
  for (const auto pfx : kPrefixes) {
    if (s.size() >= pfx.size() && s.compare(0, pfx.size(), pfx) == 0) return true;
  }
  return false;
}

std::string PeekClipboardUtf8Sample(size_t max_wchars = 512) {
  HANDLE h = GetClipboardData(CF_UNICODETEXT);
  if (!h) return "";
  const size_t byte_sz = GlobalSize(h);
  if (byte_sz < sizeof(wchar_t)) return "";
  const auto* wptr = static_cast<const wchar_t*>(GlobalLock(h));
  if (!wptr) return "";
  const size_t max_cap = std::min(byte_sz / sizeof(wchar_t), max_wchars);
  size_t wlen = 0;
  while (wlen < max_cap && wptr[wlen] != L'\0') ++wlen;
  std::string out;
  if (wlen > 0) {
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, wptr, static_cast<int>(wlen), nullptr, 0, nullptr, nullptr);
    if (needed > 0) {
      out.resize(static_cast<size_t>(needed));
      WideCharToMultiByte(CP_UTF8, 0, wptr, static_cast<int>(wlen),
                          out.data(), needed, nullptr, nullptr);
    }
  }
  GlobalUnlock(h);
  return out;
}

}  // namespace

std::string Clipboard::GetImagePngBase64(size_t max_raw_bytes) {
  const UINT png_fmt = RegisterClipboardFormatW(L"PNG");
  const bool has_png = png_fmt != 0 && IsClipboardFormatAvailable(png_fmt);
  const bool has_dibv5 = IsClipboardFormatAvailable(CF_DIBV5) != 0;
  const bool has_dib = IsClipboardFormatAvailable(CF_DIB) != 0;
  if (!has_png && !has_dibv5 && !has_dib) return "";

  const UINT html_fmt = RegisterClipboardFormatW(L"HTML Format");
  const UINT rtf_fmt = RegisterClipboardFormatW(L"Rich Text Format");
  const UINT csv_fmt = RegisterClipboardFormatW(L"CSV");

  if (!OpenClipboardWithRetry(nullptr)) return "";

  // Prefer text when rich-text apps (Excel, WPS, Word, Feishu, browsers) place
  // real text before a preview bitmap or alongside HTML/RTF/CSV, while still
  // letting actual screenshots/photos and "[图片]" placeholders sync as images.
  int text_rank = -1;
  int img_rank = -1;
  bool has_rich_doc_fmt = false;
  int rank = 0;
  for (UINT fmt = EnumClipboardFormats(0); fmt != 0;
       fmt = EnumClipboardFormats(fmt), ++rank) {
    if (text_rank < 0 &&
        (fmt == CF_UNICODETEXT || fmt == CF_TEXT || fmt == CF_OEMTEXT)) {
      text_rank = rank;
    }
    if (img_rank < 0 &&
        ((png_fmt != 0 && fmt == png_fmt) || fmt == CF_DIBV5 ||
         fmt == CF_DIB || fmt == CF_BITMAP)) {
      img_rank = rank;
    }
    // Only RTF/CSV (Word/Excel/WPS rich document copies) indicate real text
    // ahead of a preview bitmap; browsers/Electron often attach HTML Format
    // (<img src="data:image/...">) when copying an actual image!
    if ((rtf_fmt != 0 && fmt == rtf_fmt) ||
        (csv_fmt != 0 && fmt == csv_fmt)) {
      has_rich_doc_fmt = true;
    }
  }
  if (text_rank >= 0 &&
      (has_rich_doc_fmt || (img_rank >= 0 && text_rank < img_rank))) {
    const std::string sample = PeekClipboardUtf8Sample();
    constexpr std::string_view kImgPrefix = "\x01YUNDESK_IMG_PNG:";
    if (!IsImagePlaceholderText(sample) &&
        sample.compare(0, kImgPrefix.size(), kImgPrefix) != 0) {
      CloseClipboard();
      return "";
    }
  }
  std::vector<uint8_t> encoded;
  if (has_png) {
    if (HANDLE h = GetClipboardData(png_fmt)) {
      const size_t sz = GlobalSize(h);
      if (const void* ptr = sz > 0 ? GlobalLock(h) : nullptr) {
        encoded.assign(static_cast<const uint8_t*>(ptr),
                       static_cast<const uint8_t*>(ptr) + sz);
        GlobalUnlock(h);
      }
    }
  }

  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  if (encoded.empty()) {
    const UINT dib_fmt = has_dibv5 ? CF_DIBV5 : CF_DIB;
    if (HANDLE handle = GetClipboardData(dib_fmt)) {
      const size_t sz = GlobalSize(handle);
      if (const void* ptr = sz > 0 ? GlobalLock(handle) : nullptr) {
        DibToRgba(static_cast<const uint8_t*>(ptr), sz, w, h, rgba);
        GlobalUnlock(handle);
      }
    }
  }
  CloseClipboard();

  if (!encoded.empty()) {
    if (encoded.size() > max_raw_bytes) {
      int comp = 0;
      if (stbi_uc* pixels = stbi_load_from_memory(
              encoded.data(), static_cast<int>(encoded.size()), &w, &h, &comp, 3)) {
        std::vector<uint8_t> jpg;
        if (stbi_write_jpg_to_func(StbWriteToVector, &jpg, w, h, 3, pixels, 82) &&
            !jpg.empty() && jpg.size() <= max_raw_bytes) {
          encoded = std::move(jpg);
        } else {
          encoded.clear();
        }
        stbi_image_free(pixels);
      } else {
        encoded.clear();
      }
    }
  } else if (!rgba.empty() && w > 0 && h > 0) {
    stbi_write_png_to_func(StbWriteToVector, &encoded, w, h, 4, rgba.data(), w * 4);
    if (encoded.size() > max_raw_bytes) {
      encoded.clear();
      std::vector<uint8_t> rgb(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u);
      for (size_t i = 0, j = 0; i < rgba.size(); i += 4, j += 3) {
        rgb[j + 0] = rgba[i + 0];
        rgb[j + 1] = rgba[i + 1];
        rgb[j + 2] = rgba[i + 2];
      }
      stbi_write_jpg_to_func(StbWriteToVector, &encoded, w, h, 3, rgb.data(), 82);
    }
  }

  if (encoded.empty() || encoded.size() > max_raw_bytes) return "";
  return EncodeBase64(encoded.data(), encoded.size());
}

bool Clipboard::SetImagePngBase64(const std::string& base64) {
  if (base64.empty()) return false;
  const std::vector<uint8_t> raw = DecodeBase64(base64);
  if (raw.size() < 4) return false;

  int w = 0, h = 0, comp = 0;
  stbi_uc* rgba = stbi_load_from_memory(
      raw.data(), static_cast<int>(raw.size()), &w, &h, &comp, 4);
  if (!rgba || w <= 0 || h <= 0) {
    if (rgba) stbi_image_free(rgba);
    return false;
  }

  // Publish pure bitmap formats (PNG + CF_DIB + YunDesk.RemoteWrite, matching
  // Windows Win+Shift+S screenshots) WITHOUT CF_HDROP temp file paths so IDEs,
  // terminals, and chat inputs never paste a %TEMP%\screenshot_...png path string!
  const bool is_png = (raw[0] == 0x89 && raw[1] == 0x50 && raw[2] == 0x4E && raw[3] == 0x47);
  std::vector<uint8_t> png_out;
  if (!is_png) {
    stbi_write_png_to_func(StbWriteToVector, &png_out, w, h, 4, rgba, w * 4);
  }
  const uint8_t* png_ptr = is_png ? raw.data() : (png_out.empty() ? nullptr : png_out.data());
  const size_t png_len = is_png ? raw.size() : png_out.size();

  const size_t pixel_bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
  HGLOBAL dib_mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + pixel_bytes);
  if (!dib_mem) {
    stbi_image_free(rgba);
    return false;
  }
  auto* dst_buf = static_cast<uint8_t*>(GlobalLock(dib_mem));
  if (!dst_buf) {
    GlobalFree(dib_mem);
    stbi_image_free(rgba);
    return false;
  }
  BITMAPINFOHEADER hdr{};
  hdr.biSize = sizeof(BITMAPINFOHEADER);
  hdr.biWidth = w;
  hdr.biHeight = h;  // bottom-up standard DIB
  hdr.biPlanes = 1;
  hdr.biBitCount = 32;
  hdr.biCompression = BI_RGB;
  hdr.biSizeImage = static_cast<DWORD>(pixel_bytes);
  std::memcpy(dst_buf, &hdr, sizeof(BITMAPINFOHEADER));
  uint8_t* dst_pixels = dst_buf + sizeof(BITMAPINFOHEADER);
  for (int y = 0; y < h; ++y) {
    const uint8_t* src_row = rgba + static_cast<size_t>(h - 1 - y) * static_cast<size_t>(w) * 4u;
    uint8_t* dst_row = dst_pixels + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
    for (int x = 0; x < w; ++x) {
      dst_row[x * 4 + 0] = src_row[x * 4 + 2];
      dst_row[x * 4 + 1] = src_row[x * 4 + 1];
      dst_row[x * 4 + 2] = src_row[x * 4 + 0];
      dst_row[x * 4 + 3] = src_row[x * 4 + 3];
    }
  }
  GlobalUnlock(dib_mem);
  stbi_image_free(rgba);

  HWND owner = ClipboardOwner();
  if (!owner || !OpenClipboardWithRetry(owner)) {
    GlobalFree(dib_mem);
    return false;
  }
  const bool ok = EmptyClipboard() && SetClipboardData(CF_DIB, dib_mem) != nullptr;
  if (!ok) {
    GlobalFree(dib_mem);
    CloseClipboard();
    return false;
  }

  // Publish PNG format alongside CF_DIB so browsers/Electron/chat apps preserve crisp PNG.
  if (png_ptr && png_len > 0) {
    const UINT png_fmt = RegisterClipboardFormatW(L"PNG");
    if (png_fmt != 0) {
      if (HGLOBAL png_mem = GlobalAlloc(GMEM_MOVEABLE, png_len)) {
        if (void* ptr = GlobalLock(png_mem)) {
          std::memcpy(ptr, png_ptr, png_len);
          GlobalUnlock(png_mem);
          if (!SetClipboardData(png_fmt, png_mem)) GlobalFree(png_mem);
        } else {
          GlobalFree(png_mem);
        }
      }
    }
  }
  if (const UINT remote_fmt = RegisterClipboardFormatA("YunDesk.RemoteWrite")) {
    if (HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, 1)) {
      if (auto* p = static_cast<char*>(GlobalLock(m))) {
        *p = 1;
        GlobalUnlock(m);
        if (!SetClipboardData(remote_fmt, m)) GlobalFree(m);
      } else {
        GlobalFree(m);
      }
    }
  }
  CloseClipboard();
  return true;
}

bool Clipboard::SetImageFile(const std::string& path) {
  if (path.empty()) return false;
  const auto native = PathFromUtf8(path);
  if (!native.is_absolute()) return false;

  // Prepare CF_HDROP so Explorer, WeChat, Feishu, Cursor, and Electron file-paste work.
  std::wstring list = native.native();
  list.push_back(L'\0');
  list.push_back(L'\0');
  HGLOBAL drop_mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,
                                 sizeof(DROPFILES) + list.size() * sizeof(wchar_t));
  if (!drop_mem) return false;
  auto* drop = static_cast<DROPFILES*>(GlobalLock(drop_mem));
  if (!drop) { GlobalFree(drop_mem); return false; }
  drop->pFiles = sizeof(DROPFILES);
  drop->fWide = TRUE;
  std::memcpy(reinterpret_cast<char*>(drop) + sizeof(DROPFILES),
              list.data(), list.size() * sizeof(wchar_t));
  GlobalUnlock(drop_mem);

  // Also decode image bytes into CF_DIB (+ raw PNG) so browsers/AI webviews accept Ctrl+V.
  HGLOBAL dib_mem = nullptr;
  HGLOBAL png_mem = nullptr;
  std::ifstream in(native, std::ios::binary);
  if (in.is_open()) {
    std::vector<uint8_t> raw((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
    if (raw.size() >= 4 && raw.size() <= 32u * 1024u * 1024u) {
      int w = 0, h = 0, comp = 0;
      if (stbi_uc* rgba = stbi_load_from_memory(
              raw.data(), static_cast<int>(raw.size()), &w, &h, &comp, 4)) {
        if (w > 0 && h > 0) {
          const size_t pixel_bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
          dib_mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + pixel_bytes);
          if (dib_mem) {
            if (auto* dst_buf = static_cast<uint8_t*>(GlobalLock(dib_mem))) {
              BITMAPINFOHEADER hdr{};
              hdr.biSize = sizeof(BITMAPINFOHEADER);
              hdr.biWidth = w;
              hdr.biHeight = h;
              hdr.biPlanes = 1;
              hdr.biBitCount = 32;
              hdr.biCompression = BI_RGB;
              hdr.biSizeImage = static_cast<DWORD>(pixel_bytes);
              std::memcpy(dst_buf, &hdr, sizeof(BITMAPINFOHEADER));
              uint8_t* dst_pixels = dst_buf + sizeof(BITMAPINFOHEADER);
              for (int y = 0; y < h; ++y) {
                const uint8_t* src_row = rgba + static_cast<size_t>(h - 1 - y) * static_cast<size_t>(w) * 4u;
                uint8_t* dst_row = dst_pixels + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
                for (int x = 0; x < w; ++x) {
                  dst_row[x * 4 + 0] = src_row[x * 4 + 2];
                  dst_row[x * 4 + 1] = src_row[x * 4 + 1];
                  dst_row[x * 4 + 2] = src_row[x * 4 + 0];
                  dst_row[x * 4 + 3] = src_row[x * 4 + 3];
                }
              }
              GlobalUnlock(dib_mem);
            } else {
              GlobalFree(dib_mem);
              dib_mem = nullptr;
            }
          }
        }
        stbi_image_free(rgba);
      }
      if (raw[0] == 0x89 && raw[1] == 0x50 && raw[2] == 0x4E && raw[3] == 0x47) {
        png_mem = GlobalAlloc(GMEM_MOVEABLE, raw.size());
        if (png_mem) {
          if (void* ptr = GlobalLock(png_mem)) {
            std::memcpy(ptr, raw.data(), raw.size());
            GlobalUnlock(png_mem);
          } else {
            GlobalFree(png_mem);
            png_mem = nullptr;
          }
        }
      }
    }
  }

  HWND owner = ClipboardOwner();
  if (!owner || !OpenClipboardWithRetry(owner)) {
    GlobalFree(drop_mem);
    if (dib_mem) GlobalFree(dib_mem);
    if (png_mem) GlobalFree(png_mem);
    return false;
  }
  const bool ok = EmptyClipboard() && SetClipboardData(CF_HDROP, drop_mem) != nullptr;
  if (!ok) {
    GlobalFree(drop_mem);
    if (dib_mem) GlobalFree(dib_mem);
    if (png_mem) GlobalFree(png_mem);
    CloseClipboard();
    return false;
  }
  if (HGLOBAL effect = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD))) {
    if (auto* value = static_cast<DWORD*>(GlobalLock(effect))) {
      *value = DROPEFFECT_COPY;
      GlobalUnlock(effect);
      if (!SetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"), effect))
        GlobalFree(effect);
    } else {
      GlobalFree(effect);
    }
  }
  if (dib_mem && !SetClipboardData(CF_DIB, dib_mem)) GlobalFree(dib_mem);
  if (const UINT remote_fmt = RegisterClipboardFormatA("YunDesk.RemoteWrite")) {
    if (HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, 1)) {
      if (auto* p = static_cast<char*>(GlobalLock(m))) {
        *p = 1;
        GlobalUnlock(m);
        if (!SetClipboardData(remote_fmt, m)) GlobalFree(m);
      } else {
        GlobalFree(m);
      }
    }
  }
  if (png_mem) {
    const UINT png_fmt = RegisterClipboardFormatW(L"PNG");
    if (png_fmt == 0 || !SetClipboardData(png_fmt, png_mem)) GlobalFree(png_mem);
  }
  CloseClipboard();
  return true;
}

std::optional<std::vector<std::string>> Clipboard::GetFiles(size_t limit) {
  if (!IsClipboardFormatAvailable(CF_HDROP)) return std::vector<std::string>{};
  // Preserve file precedence when another process briefly holds the clipboard.
  if (!OpenClipboardWithRetry(nullptr)) return std::nullopt;
  const auto drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
  std::vector<std::string> paths;
  const UINT count = drop ? DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0) : 0;
  if (count <= limit) for (UINT i = 0; i < count; ++i) {
    const UINT size = DragQueryFileW(drop, i, nullptr, 0);
    std::wstring path(size + 1, L'\0');
    if (!size || !DragQueryFileW(drop, i, path.data(), size + 1)) break;
    path.resize(size);
    const auto utf8 = std::filesystem::path(path).u8string();
    paths.emplace_back(utf8.begin(), utf8.end());
  }
  CloseClipboard();
  if (!count || paths.size() != count) return std::nullopt;
  return paths;
}

uint64_t Clipboard::ChangeCount() { return GetClipboardSequenceNumber(); }

bool Clipboard::SetFiles(const std::vector<std::string>& paths) {
  if (paths.empty()) return false;
  std::wstring list;
  for (const auto& path : paths) {
    const auto native = PathFromUtf8(path);
    if (!native.is_absolute()) return false;
    list.append(native.native()); list.push_back(L'\0');
  }
  list.push_back(L'\0');
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,
                               sizeof(DROPFILES) + list.size() * sizeof(wchar_t));
  if (!memory) return false;
  auto* drop = static_cast<DROPFILES*>(GlobalLock(memory));
  if (!drop) { GlobalFree(memory); return false; }
  drop->pFiles = sizeof(DROPFILES); drop->fWide = TRUE;
  memcpy(reinterpret_cast<char*>(drop) + sizeof(DROPFILES), list.data(),
         list.size() * sizeof(wchar_t));
  GlobalUnlock(memory);
  // OpenClipboard(NULL) cannot own a clipboard after EmptyClipboard().
  const HWND owner = ClipboardOwner();
  if (!owner || !OpenClipboardWithRetry(owner)) { GlobalFree(memory); return false; }
  const bool ok = EmptyClipboard() && SetClipboardData(CF_HDROP, memory);
  if (!ok) GlobalFree(memory);
  if (ok) {
    // Explorer must copy these temporary files, even if the source used Cut.
    HGLOBAL effect = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
    if (effect) {
      auto* value = static_cast<DWORD*>(GlobalLock(effect));
      if (value) {
        *value = DROPEFFECT_COPY; GlobalUnlock(effect);
        if (!SetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"), effect))
          GlobalFree(effect);
      } else GlobalFree(effect);
    }
    if (const UINT remote_fmt = RegisterClipboardFormatA("YunDesk.RemoteWrite")) {
      if (HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, 1)) {
        if (auto* p = static_cast<char*>(GlobalLock(m))) {
          *p = 1;
          GlobalUnlock(m);
          if (!SetClipboardData(remote_fmt, m)) GlobalFree(m);
        } else {
          GlobalFree(m);
        }
      }
    }
  }
  CloseClipboard();
  return ok;
}

bool Clipboard::HasImage() {
  const UINT png_fmt = RegisterClipboardFormatA("PNG");
  return IsClipboardFormatAvailable(CF_DIB) ||
         IsClipboardFormatAvailable(CF_DIBV5) ||
         (png_fmt != 0 && IsClipboardFormatAvailable(png_fmt));
}

bool Clipboard::IsRestored() { return false; }

bool Clipboard::IsSensitive() {
  static const UINT excluded =
      RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
  static const UINT ignored = RegisterClipboardFormatW(L"Clipboard Viewer Ignore");
  static const UINT flags[] = {RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"),
                               RegisterClipboardFormatW(L"CanUploadToCloudClipboard")};
  if (IsClipboardFormatAvailable(excluded) || IsClipboardFormatAvailable(ignored)) return true;
  if (!IsClipboardFormatAvailable(flags[0]) && !IsClipboardFormatAvailable(flags[1])) return false;
  if (!OpenClipboardWithRetry(nullptr)) return true;  // Better one copy too few.
  bool sensitive = false;
  for (const UINT flag : flags) {
    if (!IsClipboardFormatAvailable(flag)) continue;
    const HANDLE memory = GetClipboardData(flag);
    if (!memory || GlobalSize(memory) < sizeof(DWORD)) continue;
    if (const void* data = GlobalLock(memory)) {
      DWORD allowed = 1;
      std::memcpy(&allowed, data, sizeof(allowed));
      sensitive = sensitive || !allowed;
      GlobalUnlock(memory);
    }
  }
  CloseClipboard();
  return sensitive;
}

bool Clipboard::IsRemoteWrite() {
  const UINT remote_fmt = RegisterClipboardFormatA("YunDesk.RemoteWrite");
  return remote_fmt != 0 && IsClipboardFormatAvailable(remote_fmt);
}

namespace platform {

void RunClipboardMonitor(int) {
  WNDCLASSA window_class = {};
  window_class.lpfnWndProc = ClipboardWindowProc;
  window_class.hInstance = GetModuleHandle(nullptr);
  window_class.lpszClassName = kClipboardWindowClass;
  RegisterClassA(&window_class);

  g_clipboard_window = CreateWindowA(
      kClipboardWindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
      nullptr, nullptr);
  if (!g_clipboard_window ||
      !AddClipboardFormatListener(g_clipboard_window)) {
    LOG_ERROR("Failed to initialize clipboard monitor window");
    if (g_clipboard_window) DestroyWindow(g_clipboard_window);
    g_clipboard_window = nullptr;
    return;
  }

  LOG_INFO("Clipboard event monitoring started (Windows)");
  MSG message = {};
  while (ClipboardMonitoring()) {
    const BOOL result = GetMessage(&message, nullptr, 0, 0);
    if (result == 0 || result == -1) break;
    TranslateMessage(&message);
    DispatchMessage(&message);
  }

  RemoveClipboardFormatListener(g_clipboard_window);
  DestroyWindow(g_clipboard_window);
  g_clipboard_window = nullptr;
  UnregisterClassA(kClipboardWindowClass, GetModuleHandle(nullptr));
}

void WakeClipboardMonitor() {
  if (g_clipboard_window) PostMessage(g_clipboard_window, WM_QUIT, 0, 0);
}

}  // namespace platform
}  // namespace crossdesk
