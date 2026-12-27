#ifndef CROSSDESK_PLATFORM_WINDOWS_CAPTURE_CAPTURE_UI_H_
#define CROSSDESK_PLATFORM_WINDOWS_CAPTURE_CAPTURE_UI_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidl.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// The GDI+ headers use min and max without saying whose.
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

#include "features/capture/capture_geometry.h"
#include "localization.h"

// Windows building blocks of the capture tools: pictures, drawing, small windows
// with buttons, notices and settings. All windows belong to the UI thread.
namespace crossdesk {
namespace capture {

namespace gp = Gdiplus;
using localization::Tr;  // texts in the language of the application

std::wstring Wide(const std::string& text);
std::string Narrow(const std::wstring& text);

// ------------------------------------------------------------------- UI thread

// Once, on the UI thread, before anything else here; and at the end.
bool StartCaptureUi();
void StopCaptureUi();
// Runs a function on the UI thread soon. From any thread; dropped after the end.
void RunOnUi(std::function<void()> task);
// Runs it after a delay. UI thread only.
void RunLater(unsigned milliseconds, std::function<void()> task);

// -------------------------------------------------------------------- pictures

// BGRA without gaps between the rows, the top row first. Always opaque.
struct Picture {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels;
  bool Empty() const { return pixels.empty(); }
};

Picture CropPicture(const Picture& picture, int x, int y, int width, int height);
Color AverageColor(const Picture& picture, const Rect& area);
// `area` in screen coordinates. Many pictures in a row are taken in a way that
// does not make the mouse pointer flicker. `pointer` draws it into the picture.
enum class Capturing { Once, Repeatedly };
Picture CaptureScreenArea(const RECT& area, Capturing capturing, bool pointer = false);
bool SavePicture(const Picture& picture, const std::string& png_path);
bool CopyPicture(const Picture& picture);
bool CopyPlainText(const std::string& text);
bool CopyFile(const std::string& path);
// Selects the file in Explorer.
void RevealFile(const std::string& path);

// A bitmap to draw on, with GDI+ or directly.
class Canvas {
 public:
  Canvas(int width, int height);
  ~Canvas();
  Canvas(const Canvas&) = delete;
  Canvas& operator=(const Canvas&) = delete;

  bool Valid() const { return bits_ != nullptr; }
  int Width() const { return width_; }
  int Height() const { return height_; }
  HDC Dc() const { return dc_; }
  // Direct access; flush a Graphics that draws on this first.
  uint8_t* Pixels() { return bits_; }

  void Put(const Picture& picture, int x, int y);
  // Whole pixels, so neighbouring areas leave no seam. `alpha` 0 to 1.
  void Fill(const Rect& area, Color color, double alpha = 1.0);
  Picture Take() const;

 private:
  int width_ = 0;
  int height_ = 0;
  HDC dc_ = nullptr;
  HBITMAP bitmap_ = nullptr;
  HGDIOBJ previous_ = nullptr;
  uint8_t* bits_ = nullptr;
};

// --------------------------------------------------------------------- drawing

namespace look {
constexpr Color kAccent = 0xFF1A78FF;
constexpr Color kRed = 0xFFF54040;
constexpr Color kGreen = 0xFF12B35C;
constexpr Color kNeutral = 0xFFE8EDF5;
constexpr Color kText = 0xFF171C26;
constexpr Color kSecondaryText = 0xFF545E6E;
constexpr Color kWhite = 0xFFFFFFFF;
constexpr Color kLine = 0xFFD6D6D6;
}  // namespace look

enum class Align { Left, Center, Right };

inline gp::Color ToGdi(Color c, double alpha = 1.0) {
  return gp::Color(static_cast<BYTE>((c >> 24) * alpha), static_cast<BYTE>(c >> 16),
                   static_cast<BYTE>(c >> 8), static_cast<BYTE>(c));
}
inline gp::RectF ToGdi(const Rect& r) {
  return gp::RectF(static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.w),
                   static_cast<float>(r.h));
}
inline Rect FromWin(const RECT& r) {
  return {static_cast<double>(r.left), static_cast<double>(r.top),
          static_cast<double>(r.right - r.left), static_cast<double>(r.bottom - r.top)};
}

std::unique_ptr<gp::Font> MakeFont(double pixels, bool bold = false);
void Prepare(gp::Graphics& g);  // smooth lines and text
void FillRound(gp::Graphics& g, const Rect& r, double radius, Color color, double alpha = 1.0);
void StrokeRound(gp::Graphics& g, const Rect& r, double radius, Color color, double width,
                 double alpha = 1.0);
void PutLine(gp::Graphics& g, const std::string& text, const Rect& r, double pixels, Color color,
             Align align = Align::Left, bool bold = false);
void PutParagraph(gp::Graphics& g, const std::string& text, const Rect& r, double pixels,
                  Color color, bool bold = false);
// Wraps at `max_width` unless that is 0.
Rect MeasureString(const std::string& text, double pixels, double max_width, bool bold = false);
// Pixels a button needs for its label, at least `units`. Translations are often
// longer than the Chinese texts the windows were laid out for.
double FitLabel(const std::string& label, double units, double scale);

// --------------------------------------------------------------------- windows

double ScaleOf(HMONITOR monitor);
HMONITOR MonitorAtPointer();
RECT MonitorArea(HMONITOR monitor, bool without_taskbar);

// Base of all windows here. Keeps itself alive while it is open, see Show().
class Window : public std::enable_shared_from_this<Window> {
 public:
  virtual ~Window();
  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;

  HWND hwnd() const { return hwnd_; }
  double Scale() const { return scale_; }
  double U(double units) const { return units * scale_; }
  double Fit(const std::string& label, double units) const { return FitLabel(label, units, scale_); }
  void Invalidate() const { if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE); }
  // Closes it. The object lives until the current message is done.
  void Close();
  // Leaves the window out of screenshots, recordings and remote pictures.
  void HideFromCapture();

 protected:
  Window() = default;
  bool Open(const std::string& title, DWORD style, DWORD ex_style, const RECT& frame,
            HWND owner = nullptr);
  virtual void Paint(Canvas& canvas, gp::Graphics& g) = 0;
  virtual LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam);
  virtual void OnClosed() {}
  virtual void OnScaleChanged() {}
  Rect Client() const;

 private:
  static LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  void PaintNow();

  HWND hwnd_ = nullptr;
  double scale_ = 1.0;
  std::unique_ptr<Canvas> canvas_;
};

// Number of windows opened and not closed yet.
size_t OpenWindowCount();
void CloseAllWindows();

struct PanelButton {
  enum class Look { Secondary, Primary, Green, Red };
  Rect rect;
  std::string label;
  std::string tip;
  Look look = Look::Secondary;
  bool enabled = true;
  std::function<void()> click;
};

// A window with buttons. Everything is laid out by Layout() in client pixels.
class PanelWindow : public Window {
 protected:
  std::vector<PanelButton> buttons_;
  std::string hint_;  // of the button under the pointer

  virtual void Layout() = 0;
  virtual void PaintPanel(Canvas& canvas, gp::Graphics& g) = 0;
  // Mouse input that no button has taken. Coordinates are client pixels.
  virtual void OnMouseDown(Point, int /*clicks*/) {}
  virtual void OnMouseMove(Point, bool /*pressed*/) {}
  virtual void OnMouseUp(Point) {}
  virtual void OnWheel(Point, double /*notches*/) {}
  virtual void OnKey(WPARAM key, bool control, bool shift);
  virtual HCURSOR CursorAt(Point) { return nullptr; }

  void Paint(Canvas& canvas, gp::Graphics& g) override;
  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override;
  void OnScaleChanged() override { Layout(); }

 private:
  int ButtonAt(Point p) const;
  int hover_ = -1;
  int pressed_ = -1;
  int clicks_ = 0;
  DWORD last_click_ = 0;
  POINT last_point_{};
};

// Styles of a small bar that floats above everything without taking the focus.
constexpr DWORD kFloatingStyle = WS_POPUP;
constexpr DWORD kFloatingExStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
void RoundCorners(HWND window, double radius);

// A frame drawn around an area without covering it. Clicks pass through.
std::shared_ptr<Window> ShowAreaFrame(const RECT& area, Color color, double scale);

// A short notice at the top of the screen. With a file it offers to show it.
void ShowNotice(const std::string& title, const std::string& detail = {},
                const std::string& file = {});

// -------------------------------------------------------------------- settings

// Small values that are remembered, in a JSON file. UI thread only.
class CaptureSettings {
 public:
  static CaptureSettings& Get();
  void Load(const std::string& path);

  double Number(const std::string& key, double usual) const;
  std::string Text(const std::string& key, const std::string& usual) const;
  bool Flag(const std::string& key, bool usual) const;
  bool Has(const std::string& key) const;
  void Set(const std::string& key, double value);
  void Set(const std::string& key, const std::string& value);
  void Set(const std::string& key, const char* value) { Set(key, std::string(value)); }
  void Set(const std::string& key, bool value);

 private:
  struct Data;
  CaptureSettings();
  ~CaptureSettings();
  void Save() const;
  std::unique_ptr<Data> data_;
};

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_PLATFORM_WINDOWS_CAPTURE_CAPTURE_UI_H_
