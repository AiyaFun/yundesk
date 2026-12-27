#include "platform/windows/capture/capture_ui.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <utility>

#include "filesystem_utf8.h"
#include "rd_log.h"

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace crossdesk {
namespace capture {

std::wstring Wide(const std::string& text) {
  if (text.empty()) return {};
  const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                       nullptr, 0);
  std::wstring wide(static_cast<size_t>(std::max(0, size)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
  return wide;
}

std::string Narrow(const std::wstring& text) {
  if (text.empty()) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                       nullptr, 0, nullptr, nullptr);
  std::string narrow(static_cast<size_t>(std::max(0, size)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), narrow.data(), size,
                      nullptr, nullptr);
  return narrow;
}

// ------------------------------------------------------------------- UI thread

namespace {

constexpr UINT kRunTasks = WM_APP + 1;
constexpr wchar_t kDispatcherClass[] = L"YunDesk.CaptureDispatcher";

struct Dispatcher {
  std::mutex mutex;
  std::deque<std::function<void()>> tasks;  // guarded by mutex
  HWND window = nullptr;                    // guarded by mutex
  std::vector<std::pair<UINT_PTR, std::function<void()>>> timers;  // UI thread
  UINT_PTR next_timer = 1;
  ULONG_PTR gdiplus = 0;
};
Dispatcher& TheDispatcher() {
  static Dispatcher dispatcher;
  return dispatcher;
}

LRESULT CALLBACK DispatcherProcedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  Dispatcher& d = TheDispatcher();
  if (message == kRunTasks) {
    std::deque<std::function<void()>> tasks;
    {
      std::lock_guard<std::mutex> lock(d.mutex);
      tasks.swap(d.tasks);
    }
    for (auto& task : tasks) task();
    return 0;
  }
  if (message == WM_TIMER) {
    KillTimer(hwnd, wparam);
    for (size_t i = 0; i < d.timers.size(); ++i) {
      if (d.timers[i].first != wparam) continue;
      const std::function<void()> task = std::move(d.timers[i].second);
      d.timers.erase(d.timers.begin() + static_cast<std::ptrdiff_t>(i));
      task();
      break;
    }
    return 0;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

std::vector<std::shared_ptr<Window>>& OpenWindows() {
  static std::vector<std::shared_ptr<Window>> windows;
  return windows;
}

// The clipboard belongs to a window; ours come and go.
HWND ClipboardWindow() {
  std::lock_guard<std::mutex> lock(TheDispatcher().mutex);
  return TheDispatcher().window;
}

}  // namespace

bool StartCaptureUi() {
  Dispatcher& d = TheDispatcher();
  if (d.window) return true;
  gp::GdiplusStartupInput input;
  if (gp::GdiplusStartup(&d.gdiplus, &input, nullptr) != gp::Ok) return false;
  WNDCLASSW wc{};
  wc.lpfnWndProc = DispatcherProcedure;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kDispatcherClass;
  RegisterClassW(&wc);
  const HWND window = CreateWindowExW(0, kDispatcherClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                      wc.hInstance, nullptr);
  std::lock_guard<std::mutex> lock(d.mutex);
  d.window = window;
  return window != nullptr;
}

void StopCaptureUi() {
  Dispatcher& d = TheDispatcher();
  CloseAllWindows();
  HWND window = nullptr;
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    window = std::exchange(d.window, nullptr);
    d.tasks.clear();
  }
  d.timers.clear();
  if (window) DestroyWindow(window);
  OpenWindows().clear();
  if (d.gdiplus) gp::GdiplusShutdown(std::exchange(d.gdiplus, 0));
}

void RunOnUi(std::function<void()> task) {
  Dispatcher& d = TheDispatcher();
  std::lock_guard<std::mutex> lock(d.mutex);
  if (!d.window) return;
  d.tasks.push_back(std::move(task));
  PostMessageW(d.window, kRunTasks, 0, 0);
}

void RunLater(unsigned milliseconds, std::function<void()> task) {
  Dispatcher& d = TheDispatcher();
  if (!d.window) return;
  const UINT_PTR id = d.next_timer++;
  d.timers.emplace_back(id, std::move(task));
  SetTimer(d.window, id, milliseconds, nullptr);
}

// -------------------------------------------------------------------- pictures

Picture CropPicture(const Picture& picture, int x, int y, int width, int height) {
  const int x0 = std::clamp(x, 0, picture.width);
  const int y0 = std::clamp(y, 0, picture.height);
  Picture part;
  part.width = std::clamp(x + width, x0, picture.width) - x0;
  part.height = std::clamp(y + height, y0, picture.height) - y0;
  if (part.width <= 0 || part.height <= 0) return {};
  const size_t row = static_cast<size_t>(part.width) * 4;
  part.pixels.resize(row * part.height);
  for (int i = 0; i < part.height; ++i) {
    std::memcpy(part.pixels.data() + row * i,
                picture.pixels.data() + (static_cast<size_t>(y0 + i) * picture.width + x0) * 4, row);
  }
  return part;
}

Color AverageColor(const Picture& picture, const Rect& area) {
  const int x0 = std::clamp(static_cast<int>(std::floor(area.x)), 0, std::max(0, picture.width - 1));
  const int y0 = std::clamp(static_cast<int>(std::floor(area.y)), 0, std::max(0, picture.height - 1));
  const int x1 = std::clamp(static_cast<int>(std::ceil(area.Right())), x0 + 1, std::max(x0 + 1, picture.width));
  const int y1 = std::clamp(static_cast<int>(std::ceil(area.Bottom())), y0 + 1, std::max(y0 + 1, picture.height));
  if (picture.Empty()) return 0xFFB3B3B3;
  uint64_t sum[3] = {};
  for (int y = y0; y < y1; ++y) {
    const uint8_t* p = picture.pixels.data() + (static_cast<size_t>(y) * picture.width + x0) * 4;
    for (int x = x0; x < x1; ++x, p += 4) {
      for (int c = 0; c < 3; ++c) sum[c] += p[c];
    }
  }
  const uint64_t n = static_cast<uint64_t>(x1 - x0) * (y1 - y0);
  return 0xFF000000u | static_cast<Color>(sum[2] / n) << 16 | static_cast<Color>(sum[1] / n) << 8 |
         static_cast<Color>(sum[0] / n);
}

Canvas::Canvas(int width, int height) : width_(std::max(1, width)), height_(std::max(1, height)) {
  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(info.bmiHeader);
  info.bmiHeader.biWidth = width_;
  info.bmiHeader.biHeight = -height_;  // top row first
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  dc_ = CreateCompatibleDC(nullptr);
  void* bits = nullptr;
  bitmap_ = dc_ ? CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
  if (!bitmap_) return;
  previous_ = SelectObject(dc_, bitmap_);
  bits_ = static_cast<uint8_t*>(bits);
}

Canvas::~Canvas() {
  if (previous_) SelectObject(dc_, previous_);
  if (bitmap_) DeleteObject(bitmap_);
  if (dc_) DeleteDC(dc_);
}

void Canvas::Put(const Picture& picture, int x, int y) {
  if (!bits_ || picture.Empty()) return;
  GdiFlush();
  const int x0 = std::max(0, x);
  const int x1 = std::min(width_, x + picture.width);
  if (x1 <= x0) return;
  for (int row = std::max(0, y); row < std::min(height_, y + picture.height); ++row) {
    std::memcpy(bits_ + (static_cast<size_t>(row) * width_ + x0) * 4,
                picture.pixels.data() + (static_cast<size_t>(row - y) * picture.width + (x0 - x)) * 4,
                static_cast<size_t>(x1 - x0) * 4);
  }
}

void Canvas::Fill(const Rect& area, Color color, double alpha) {
  if (!bits_) return;
  GdiFlush();
  const int x0 = std::clamp(static_cast<int>(std::floor(area.x)), 0, width_);
  const int y0 = std::clamp(static_cast<int>(std::floor(area.y)), 0, height_);
  const int x1 = std::clamp(static_cast<int>(std::ceil(area.Right())), x0, width_);
  const int y1 = std::clamp(static_cast<int>(std::ceil(area.Bottom())), y0, height_);
  const int a = static_cast<int>(std::lround(std::clamp(alpha, 0.0, 1.0) * 256.0));
  const int channels[3] = {static_cast<int>(color & 255), static_cast<int>(color >> 8 & 255),
                           static_cast<int>(color >> 16 & 255)};
  for (int y = y0; y < y1; ++y) {
    uint8_t* p = bits_ + (static_cast<size_t>(y) * width_ + x0) * 4;
    for (int x = x0; x < x1; ++x, p += 4) {
      for (int c = 0; c < 3; ++c) {
        p[c] = static_cast<uint8_t>(p[c] + (channels[c] - p[c]) * a / 256);
      }
    }
  }
}

Picture Canvas::Take() const {
  Picture picture;
  if (!bits_) return picture;
  GdiFlush();
  picture.width = width_;
  picture.height = height_;
  picture.pixels.assign(bits_, bits_ + static_cast<size_t>(width_) * height_ * 4);
  for (size_t i = 3; i < picture.pixels.size(); i += 4) picture.pixels[i] = 255;
  return picture;
}

Picture CaptureScreenArea(const RECT& area, Capturing capturing, bool pointer) {
  Canvas canvas(area.right - area.left, area.bottom - area.top);
  if (!canvas.Valid()) return {};
  const HDC screen = GetDC(nullptr);
  const BOOL copied = BitBlt(canvas.Dc(), 0, 0, canvas.Width(), canvas.Height(), screen, area.left,
                             area.top, SRCCOPY | (capturing == Capturing::Once ? CAPTUREBLT : 0));
  ReleaseDC(nullptr, screen);
  if (!copied) return {};
  if (pointer) {
    CURSORINFO info{};
    info.cbSize = sizeof(info);
    ICONINFO icon{};
    if (GetCursorInfo(&info) && (info.flags & CURSOR_SHOWING) && GetIconInfo(info.hCursor, &icon)) {
      DrawIconEx(canvas.Dc(), info.ptScreenPos.x - area.left - static_cast<int>(icon.xHotspot),
                 info.ptScreenPos.y - area.top - static_cast<int>(icon.yHotspot), info.hCursor, 0, 0,
                 0, nullptr, DI_NORMAL | DI_DEFAULTSIZE);
      if (icon.hbmMask) DeleteObject(icon.hbmMask);
      if (icon.hbmColor) DeleteObject(icon.hbmColor);
    }
  }
  return canvas.Take();
}

namespace {

// image/png of GDI+.
constexpr CLSID kPngEncoder = {
    0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};

std::unique_ptr<gp::Bitmap> AsBitmap(const Picture& picture) {
  return std::make_unique<gp::Bitmap>(picture.width, picture.height, picture.width * 4,
                                      PixelFormat32bppRGB,
                                      const_cast<BYTE*>(picture.pixels.data()));
}

HGLOBAL CopyToGlobal(const void* data, size_t size) {
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
  if (!memory) return nullptr;
  if (void* target = GlobalLock(memory)) {
    std::memcpy(target, data, size);
    GlobalUnlock(memory);
    return memory;
  }
  GlobalFree(memory);
  return nullptr;
}

// Other programs may hold the clipboard for a moment.
bool OpenOurClipboard() {
  const HWND owner = ClipboardWindow();
  for (int i = 0; owner && i < 20; ++i) {
    if (OpenClipboard(owner)) return true;
    Sleep(10);
  }
  return false;
}

// Owned by the clipboard afterwards, or freed.
bool Offer(UINT format, HGLOBAL memory) {
  if (!memory) return false;
  if (format && SetClipboardData(format, memory)) return true;
  GlobalFree(memory);
  return false;
}

}  // namespace

bool SavePicture(const Picture& picture, const std::string& png_path) {
  if (picture.Empty() || png_path.empty()) return false;
  const auto path = PathFromUtf8(png_path);
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  return AsBitmap(picture)->Save(path.wstring().c_str(), &kPngEncoder, nullptr) == gp::Ok;
}

bool CopyPicture(const Picture& picture) {
  if (picture.Empty()) return false;
  // PNG keeps the picture as it is for browsers and chat programs, a DIB is what
  // everything else reads.
  std::vector<uint8_t> png;
  IStream* stream = nullptr;
  if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) {
    HGLOBAL memory = nullptr;
    STATSTG stat{};
    if (AsBitmap(picture)->Save(stream, &kPngEncoder, nullptr) == gp::Ok &&
        SUCCEEDED(GetHGlobalFromStream(stream, &memory)) &&
        SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME))) {
      if (const void* data = GlobalLock(memory)) {
        const auto* bytes = static_cast<const uint8_t*>(data);
        png.assign(bytes, bytes + stat.cbSize.QuadPart);
        GlobalUnlock(memory);
      }
    }
    stream->Release();
  }
  const size_t row = static_cast<size_t>(picture.width) * 4;
  std::vector<uint8_t> dib(sizeof(BITMAPINFOHEADER) + row * picture.height);
  BITMAPINFOHEADER header{};
  header.biSize = sizeof(header);
  header.biWidth = picture.width;
  header.biHeight = picture.height;  // bottom row first, which every program can read
  header.biPlanes = 1;
  header.biBitCount = 32;
  header.biCompression = BI_RGB;
  header.biSizeImage = static_cast<DWORD>(row * picture.height);
  std::memcpy(dib.data(), &header, sizeof(header));
  for (int y = 0; y < picture.height; ++y) {
    std::memcpy(dib.data() + sizeof(header) + row * y,
                picture.pixels.data() + row * (picture.height - 1 - y), row);
  }
  if (!OpenOurClipboard()) return false;
  EmptyClipboard();
  if (!png.empty()) {
    Offer(RegisterClipboardFormatW(L"PNG"), CopyToGlobal(png.data(), png.size()));
  }
  const bool copied = Offer(CF_DIB, CopyToGlobal(dib.data(), dib.size()));
  CloseClipboard();
  return copied;
}

bool CopyPlainText(const std::string& text) {
  if (text.empty()) return false;
  // Editors expect CR LF.
  std::wstring wide;
  for (const wchar_t c : Wide(text)) {
    if (c == L'\n' && (wide.empty() || wide.back() != L'\r')) wide += L'\r';
    wide += c;
  }
  if (!OpenOurClipboard()) return false;
  EmptyClipboard();
  const bool copied =
      Offer(CF_UNICODETEXT, CopyToGlobal(wide.c_str(), (wide.size() + 1) * sizeof(wchar_t)));
  CloseClipboard();
  return copied;
}

bool CopyFile(const std::string& path) {
  const std::wstring name = PathFromUtf8(path).wstring();
  std::vector<uint8_t> data(sizeof(DROPFILES) + (name.size() + 2) * sizeof(wchar_t));
  DROPFILES header{};
  header.pFiles = sizeof(DROPFILES);
  header.fWide = TRUE;
  std::memcpy(data.data(), &header, sizeof(header));
  std::memcpy(data.data() + sizeof(header), name.c_str(), name.size() * sizeof(wchar_t));
  if (!OpenOurClipboard()) return false;
  EmptyClipboard();
  const bool copied = Offer(CF_HDROP, CopyToGlobal(data.data(), data.size()));
  CloseClipboard();
  return copied;
}

void RevealFile(const std::string& path) {
  PIDLIST_ABSOLUTE item = ILCreateFromPathW(PathFromUtf8(path).make_preferred().wstring().c_str());
  if (!item) return;
  SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
  ILFree(item);
}

// --------------------------------------------------------------------- drawing

std::unique_ptr<gp::Font> MakeFont(double pixels, bool bold) {
  static const wchar_t* const family = [] {
    for (const wchar_t* name : {L"Microsoft YaHei UI", L"Microsoft YaHei"}) {
      if (gp::FontFamily(name).IsAvailable()) return name;
    }
    return L"Segoe UI";
  }();
  return std::make_unique<gp::Font>(family, static_cast<gp::REAL>(std::max(1.0, pixels)),
                                    bold ? gp::FontStyleBold : gp::FontStyleRegular, gp::UnitPixel);
}

void Prepare(gp::Graphics& g) {
  g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
  g.SetTextRenderingHint(gp::TextRenderingHintClearTypeGridFit);
  g.SetInterpolationMode(gp::InterpolationModeHighQualityBicubic);
  g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
}

namespace {

void RoundPath(gp::GraphicsPath& path, const Rect& r, double radius) {
  const float d = static_cast<float>(std::min({radius * 2.0, r.w, r.h}));
  const gp::RectF b = ToGdi(r);
  if (d <= 0.5f) {
    path.AddRectangle(b);
    return;
  }
  path.AddArc(b.X, b.Y, d, d, 180, 90);
  path.AddArc(b.GetRight() - d, b.Y, d, d, 270, 90);
  path.AddArc(b.GetRight() - d, b.GetBottom() - d, d, d, 0, 90);
  path.AddArc(b.X, b.GetBottom() - d, d, d, 90, 90);
  path.CloseFigure();
}

}  // namespace

void FillRound(gp::Graphics& g, const Rect& r, double radius, Color color, double alpha) {
  gp::GraphicsPath path;
  RoundPath(path, r, radius);
  const gp::SolidBrush brush(ToGdi(color, alpha));
  g.FillPath(&brush, &path);
}

void StrokeRound(gp::Graphics& g, const Rect& r, double radius, Color color, double width,
                 double alpha) {
  gp::GraphicsPath path;
  RoundPath(path, r, radius);
  const gp::Pen pen(ToGdi(color, alpha), static_cast<gp::REAL>(width));
  g.DrawPath(&pen, &path);
}

void PutLine(gp::Graphics& g, const std::string& text, const Rect& r, double pixels, Color color,
             Align align, bool bold) {
  if (text.empty()) return;
  gp::StringFormat format(gp::StringFormat::GenericTypographic());
  format.SetFormatFlags(gp::StringFormatFlagsNoWrap);
  format.SetTrimming(gp::StringTrimmingEllipsisCharacter);
  format.SetLineAlignment(gp::StringAlignmentCenter);
  format.SetAlignment(align == Align::Left     ? gp::StringAlignmentNear
                      : align == Align::Center ? gp::StringAlignmentCenter
                                               : gp::StringAlignmentFar);
  const gp::SolidBrush brush(ToGdi(color));
  g.DrawString(Wide(text).c_str(), -1, MakeFont(pixels, bold).get(), ToGdi(r), &format, &brush);
}

void PutParagraph(gp::Graphics& g, const std::string& text, const Rect& r, double pixels,
                  Color color, bool bold) {
  if (text.empty()) return;
  gp::StringFormat format(gp::StringFormat::GenericTypographic());
  format.SetFormatFlags(format.GetFormatFlags() & ~gp::StringFormatFlagsLineLimit);
  const gp::SolidBrush brush(ToGdi(color));
  g.DrawString(Wide(text).c_str(), -1, MakeFont(pixels, bold).get(), ToGdi(r), &format, &brush);
}

Rect MeasureString(const std::string& text, double pixels, double max_width, bool bold) {
  static Canvas canvas(1, 1);
  gp::Graphics g(canvas.Dc());
  Prepare(g);
  gp::StringFormat format(gp::StringFormat::GenericTypographic());
  format.SetFormatFlags((format.GetFormatFlags() & ~gp::StringFormatFlagsLineLimit) |
                        gp::StringFormatFlagsMeasureTrailingSpaces |
                        (max_width > 0.0 ? 0 : gp::StringFormatFlagsNoWrap));
  const gp::RectF layout(0, 0, max_width > 0.0 ? static_cast<float>(max_width) : 1e6f, 1e6f);
  gp::RectF bounds;
  g.MeasureString(Wide(text).c_str(), -1, MakeFont(pixels, bold).get(), layout, &format, &bounds);
  return {0.0, 0.0, bounds.Width, bounds.Height};
}

double FitLabel(const std::string& label, double units, double scale) {
  return std::max(units * scale, std::ceil(MeasureString(label, 13.0 * scale, 0.0, true).w) + 20.0 * scale);
}

// --------------------------------------------------------------------- windows

double ScaleOf(HMONITOR monitor) {
  UINT x = 96;
  UINT y = 96;
  if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y)) || x == 0) return 1.0;
  return x / 96.0;
}

HMONITOR MonitorAtPointer() {
  POINT p{};
  GetCursorPos(&p);
  return MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
}

RECT MonitorArea(HMONITOR monitor, bool without_taskbar) {
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  if (!GetMonitorInfoW(monitor, &info)) return {0, 0, 1280, 720};
  return without_taskbar ? info.rcWork : info.rcMonitor;
}

void RoundCorners(HWND window, double radius) {
  RECT r{};
  GetWindowRect(window, &r);
  const int d = static_cast<int>(std::lround(radius * 2.0));
  // The system owns the region afterwards.
  SetWindowRgn(window, CreateRoundRectRgn(0, 0, r.right - r.left + 1, r.bottom - r.top + 1, d, d),
               TRUE);
}

Window::~Window() {
  if (hwnd_) {
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
    DestroyWindow(hwnd_);
  }
}

bool Window::Open(const std::string& title, DWORD style, DWORD ex_style, const RECT& frame,
                  HWND owner) {
  static constexpr wchar_t kClass[] = L"YunDesk.CaptureWindow";
  static const ATOM registered = [] {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = Window::Procedure;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    wc.lpszClassName = kClass;
    return RegisterClassExW(&wc);
  }();
  if (!registered || hwnd_) return false;
  scale_ = ScaleOf(MonitorFromRect(&frame, MONITOR_DEFAULTTONEAREST));
  CreateWindowExW(ex_style, kClass, Wide(title).c_str(), style, frame.left, frame.top,
                  frame.right - frame.left, frame.bottom - frame.top, owner, nullptr,
                  GetModuleHandleW(nullptr), this);
  if (!hwnd_) return false;
  OpenWindows().push_back(shared_from_this());
  return true;
}

void Window::Close() {
  if (hwnd_) DestroyWindow(hwnd_);
}

void Window::HideFromCapture() {
  // Before Windows 10 2004 this fails and the window stays visible.
  if (hwnd_) SetWindowDisplayAffinity(hwnd_, WDA_EXCLUDEFROMCAPTURE);
}

Rect Window::Client() const {
  RECT r{};
  if (hwnd_) GetClientRect(hwnd_, &r);
  return FromWin(r);
}

LRESULT Window::OnMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  return DefWindowProcW(hwnd_, message, wparam, lparam);
}

void Window::PaintNow() {
  PAINTSTRUCT ps{};
  const HDC dc = BeginPaint(hwnd_, &ps);
  const Rect client = Client();
  const int w = std::max(1, static_cast<int>(client.w));
  const int h = std::max(1, static_cast<int>(client.h));
  if (!canvas_ || canvas_->Width() != w || canvas_->Height() != h) {
    canvas_ = std::make_unique<Canvas>(w, h);
  }
  if (canvas_->Valid()) {
    {
      gp::Graphics g(canvas_->Dc());
      Prepare(g);
      Paint(*canvas_, g);
      g.Flush(gp::FlushIntentionSync);
    }
    BitBlt(dc, 0, 0, w, h, canvas_->Dc(), 0, 0, SRCCOPY);
  }
  EndPaint(hwnd_, &ps);
}

LRESULT CALLBACK Window::Procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* window = static_cast<Window*>(
        reinterpret_cast<const CREATESTRUCTW*>(lparam)->lpCreateParams);
    window->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
    return DefWindowProcW(hwnd, message, wparam, lparam);
  }
  auto* raw = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (!raw) return DefWindowProcW(hwnd, message, wparam, lparam);
  // A handler may close the window; the object has to outlive its message.
  const std::shared_ptr<Window> window = raw->weak_from_this().lock();
  switch (message) {
    case WM_PAINT: raw->PaintNow(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_DPICHANGED: {
      raw->scale_ = LOWORD(wparam) / 96.0;
      const RECT& r = *reinterpret_cast<const RECT*>(lparam);
      SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      raw->OnScaleChanged();
      raw->Invalidate();
      return 0;
    }
    case WM_NCDESTROY: {
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      raw->hwnd_ = nullptr;
      raw->OnClosed();
      auto& windows = OpenWindows();
      windows.erase(std::remove(windows.begin(), windows.end(), window), windows.end());
      return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    default: return raw->OnMessage(message, wparam, lparam);
  }
}

size_t OpenWindowCount() { return OpenWindows().size(); }

void CloseAllWindows() {
  const std::vector<std::shared_ptr<Window>> windows = OpenWindows();
  for (const auto& window : windows) window->Close();
}

// ------------------------------------------------------------- windows with buttons

int PanelWindow::ButtonAt(Point p) const {
  for (size_t i = 0; i < buttons_.size(); ++i) {
    if (buttons_[i].rect.Contains(p)) return static_cast<int>(i);
  }
  return -1;
}

void PanelWindow::Paint(Canvas& canvas, gp::Graphics& g) {
  PaintPanel(canvas, g);
  for (size_t i = 0; i < buttons_.size(); ++i) {
    const PanelButton& b = buttons_[i];
    Color back = look::kNeutral;
    Color front = look::kWhite;
    switch (b.look) {
      case PanelButton::Look::Secondary: front = look::kText; break;
      case PanelButton::Look::Primary: back = look::kAccent; break;
      case PanelButton::Look::Green: back = look::kGreen; break;
      case PanelButton::Look::Red: back = look::kRed; break;
    }
    const double alpha = b.enabled ? 1.0 : 0.45;
    FillRound(g, b.rect, U(6.0), back, alpha);
    if (b.enabled && static_cast<int>(i) == hover_) {
      FillRound(g, b.rect, U(6.0), 0xFF000000, static_cast<int>(i) == pressed_ ? 0.14 : 0.06);
    }
    PutLine(g, b.label, b.rect, U(13.0), b.enabled ? front : look::kSecondaryText, Align::Center,
            b.look != PanelButton::Look::Secondary);
  }
}

void PanelWindow::OnKey(WPARAM key, bool, bool) {
  if (key == VK_ESCAPE) Close();
}

LRESULT PanelWindow::OnMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  const Point p{static_cast<double>(GET_X_LPARAM(lparam)), static_cast<double>(GET_Y_LPARAM(lparam))};
  switch (message) {
    case WM_SIZE:
      if (wparam != SIZE_MINIMIZED) {
        Layout();
        Invalidate();
      }
      return 0;
    case WM_LBUTTONDOWN: {
      const DWORD now = GetTickCount();
      const bool again = now - last_click_ <= GetDoubleClickTime() &&
                         std::abs(last_point_.x - p.x) <= GetSystemMetrics(SM_CXDOUBLECLK) &&
                         std::abs(last_point_.y - p.y) <= GetSystemMetrics(SM_CYDOUBLECLK);
      clicks_ = again ? clicks_ + 1 : 1;
      last_click_ = now;
      last_point_ = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      SetCapture(hwnd());
      pressed_ = ButtonAt(p);
      if (pressed_ < 0) OnMouseDown(p, clicks_);
      Invalidate();
      return 0;
    }
    case WM_MOUSEMOVE: {
      const int hover = pressed_ >= 0 && ButtonAt(p) != pressed_ ? -1 : ButtonAt(p);
      if (hover != hover_) {
        hover_ = hover;
        hint_ = hover >= 0 ? buttons_[static_cast<size_t>(hover)].tip : std::string();
        Invalidate();
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd(), 0};
        TrackMouseEvent(&track);
      }
      if (pressed_ < 0) OnMouseMove(p, (wparam & MK_LBUTTON) != 0);
      return 0;
    }
    case WM_MOUSELEAVE:
      hover_ = -1;
      hint_.clear();
      Invalidate();
      return 0;
    case WM_LBUTTONUP: {
      if (GetCapture() == hwnd()) ReleaseCapture();
      const int pressed = std::exchange(pressed_, -1);
      Invalidate();
      if (pressed < 0) {
        OnMouseUp(p);
      } else if (pressed == ButtonAt(p) && static_cast<size_t>(pressed) < buttons_.size() &&
                 buttons_[static_cast<size_t>(pressed)].enabled) {
        // Copied: the handler may lay the buttons out anew.
        const std::function<void()> click = buttons_[static_cast<size_t>(pressed)].click;
        if (click) click();
      }
      return 0;
    }
    case WM_MOUSEWHEEL: {
      POINT at{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      ScreenToClient(hwnd(), &at);
      OnWheel({static_cast<double>(at.x), static_cast<double>(at.y)},
              GET_WHEEL_DELTA_WPARAM(wparam) / static_cast<double>(WHEEL_DELTA));
      return 0;
    }
    case WM_SETCURSOR: {
      if (LOWORD(lparam) != HTCLIENT) break;
      POINT at{};
      GetCursorPos(&at);
      ScreenToClient(hwnd(), &at);
      const Point q{static_cast<double>(at.x), static_cast<double>(at.y)};
      HCURSOR cursor = ButtonAt(q) >= 0 ? nullptr : CursorAt(q);
      SetCursor(cursor ? cursor : LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)));  // IDC_ARROW
      return TRUE;
    }
    case WM_KEYDOWN:
      OnKey(wparam, GetKeyState(VK_CONTROL) < 0, GetKeyState(VK_SHIFT) < 0);
      return 0;
    default: break;
  }
  return Window::OnMessage(message, wparam, lparam);
}

// ------------------------------------------------------------------------ frame

namespace {

class AreaFrame : public Window {
 public:
  bool Show(const RECT& area, Color color, double scale) {
    color_ = color;
    const int margin = static_cast<int>(std::lround(5.0 * scale));
    const RECT outer{area.left - margin, area.top - margin, area.right + margin, area.bottom + margin};
    if (!Open("", WS_POPUP, kFloatingExStyle | WS_EX_LAYERED | WS_EX_TRANSPARENT, outer)) return false;
    SetLayeredWindowAttributes(hwnd(), 0, 255, LWA_ALPHA);
    // Only the border exists; what is being captured is never covered.
    const int w = outer.right - outer.left;
    const int h = outer.bottom - outer.top;
    HRGN region = CreateRectRgn(0, 0, w, h);
    HRGN hole = CreateRectRgn(margin, margin, w - margin, h - margin);
    CombineRgn(region, region, hole, RGN_DIFF);
    DeleteObject(hole);
    SetWindowRgn(hwnd(), region, FALSE);
    ShowWindow(hwnd(), SW_SHOWNOACTIVATE);
    return true;
  }

 protected:
  void Paint(Canvas& canvas, gp::Graphics&) override {
    // A white edge on both sides, so it stands out on any background.
    canvas.Fill({0, 0, 1e6, 1e6}, look::kWhite);
    const double edge = std::max(1.0, std::floor(Scale()));
    canvas.Fill(Client().Inset(edge), color_);
    const double margin = std::lround(5.0 * Scale());
    canvas.Fill(Client().Inset(margin - edge), look::kWhite);
  }

 private:
  Color color_ = look::kRed;
};

}  // namespace

std::shared_ptr<Window> ShowAreaFrame(const RECT& area, Color color, double scale) {
  auto frame = std::make_shared<AreaFrame>();
  return frame->Show(area, color, scale) ? frame : nullptr;
}

// ----------------------------------------------------------------------- notice

namespace {

class Notice : public PanelWindow {
 public:
  bool Show(const std::string& title, const std::string& detail, const std::string& file) {
    title_ = title;
    detail_ = detail;
    const HMONITOR monitor = MonitorAtPointer();
    const double scale = ScaleOf(monitor);
    const RECT area = MonitorArea(monitor, true);
    // A path may be cut, a sentence may not.
    const double detail_w = MeasureString(detail, 12.0 * scale, 0.0).w;
    const double text = std::max(MeasureString(title, 14.0 * scale, 0.0, true).w,
                                 file.empty() ? detail_w : std::min(420.0 * scale, detail_w));
    button_w_ = file.empty() ? 0.0 : FitLabel(Tr("打开位置"), 80.0, scale);
    const double button = file.empty() ? 0.0 : button_w_ + 16.0 * scale;
    const int w = static_cast<int>(std::min(text + 36.0 * scale + button,
                                            static_cast<double>(area.right - area.left) - 24.0));
    const int h = static_cast<int>((detail.empty() ? 40.0 : 60.0) * scale);
    const int x = (area.left + area.right - w) / 2;
    const int y = area.top + static_cast<int>(36.0 * scale);
    if (!Open("", kFloatingStyle, kFloatingExStyle, {x, y, x + w, y + h})) return false;
    if (!file.empty()) {
      PanelButton show;
      show.label = Tr("打开位置");
      show.click = [this, file] {
        RevealFile(file);
        Close();
      };
      buttons_.push_back(show);
    }
    Layout();
    RoundCorners(hwnd(), U(9.0));
    ShowWindow(hwnd(), SW_SHOWNOACTIVATE);
    const std::weak_ptr<Window> weak = weak_from_this();
    RunLater(file.empty() ? 2600 : 5000, [weak] {
      if (const auto window = weak.lock()) window->Close();
    });
    return true;
  }

 protected:
  void Layout() override {
    if (!buttons_.empty()) {
      buttons_[0].rect = {Client().w - U(12.0) - button_w_, Client().h / 2.0 - U(13.0), button_w_, U(26.0)};
    }
  }
  void PaintPanel(Canvas& canvas, gp::Graphics& g) override {
    canvas.Fill(Client(), look::kWhite);
    StrokeRound(g, Client().Inset(0.5), U(9.0), look::kLine, 1.0);
    const double w = Client().w - U(32.0) - (buttons_.empty() ? 0.0 : button_w_ + U(16.0));
    if (detail_.empty()) {
      PutLine(g, title_, {U(16.0), 0.0, w, Client().h}, U(14.0), look::kText, Align::Left, true);
    } else {
      PutLine(g, title_, {U(16.0), U(8.0), w, U(22.0)}, U(14.0), look::kText, Align::Left, true);
      PutLine(g, detail_, {U(16.0), U(31.0), w, U(20.0)}, U(12.0), look::kSecondaryText);
    }
  }

 private:
  std::string title_;
  std::string detail_;
  double button_w_ = 0.0;
};

}  // namespace

void ShowNotice(const std::string& title, const std::string& detail, const std::string& file) {
  static std::weak_ptr<Window> last;
  if (const auto window = last.lock()) window->Close();
  auto notice = std::make_shared<Notice>();
  if (notice->Show(title, detail, file)) last = notice;
}

// -------------------------------------------------------------------- settings

struct CaptureSettings::Data {
  std::string path;
  nlohmann::json values = nlohmann::json::object();
};

CaptureSettings::CaptureSettings() : data_(std::make_unique<Data>()) {}
CaptureSettings::~CaptureSettings() = default;

CaptureSettings& CaptureSettings::Get() {
  static CaptureSettings settings;
  return settings;
}

void CaptureSettings::Load(const std::string& path) {
  data_->path = path;
  std::ifstream in(PathFromUtf8(path));
  if (!in.is_open()) return;
  nlohmann::json values = nlohmann::json::parse(in, nullptr, false);
  if (values.is_object()) data_->values = std::move(values);
}

void CaptureSettings::Save() const {
  if (data_->path.empty()) return;
  std::error_code error;
  const auto path = PathFromUtf8(data_->path);
  std::filesystem::create_directories(path.parent_path(), error);
  std::ofstream out(path, std::ios::trunc);
  if (out.is_open()) out << data_->values.dump(2);
  if (!out.good()) LOG_WARN("Capture settings could not be saved");
}

bool CaptureSettings::Has(const std::string& key) const { return data_->values.contains(key); }

double CaptureSettings::Number(const std::string& key, double usual) const {
  const auto it = data_->values.find(key);
  return it != data_->values.end() && it->is_number() ? it->get<double>() : usual;
}
std::string CaptureSettings::Text(const std::string& key, const std::string& usual) const {
  const auto it = data_->values.find(key);
  return it != data_->values.end() && it->is_string() ? it->get<std::string>() : usual;
}
bool CaptureSettings::Flag(const std::string& key, bool usual) const {
  const auto it = data_->values.find(key);
  return it != data_->values.end() && it->is_boolean() ? it->get<bool>() : usual;
}
void CaptureSettings::Set(const std::string& key, double value) {
  data_->values[key] = value;
  Save();
}
void CaptureSettings::Set(const std::string& key, const std::string& value) {
  data_->values[key] = value;
  Save();
}
void CaptureSettings::Set(const std::string& key, bool value) {
  data_->values[key] = value;
  Save();
}

}  // namespace capture
}  // namespace crossdesk
