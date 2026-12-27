// Release builds define NDEBUG; the checks below must run regardless.
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include "features/capture/hotkey_spec_win.h"
#include "features/capture/overlay_model.h"
#include "features/capture/translate_common.h"
#include "localization.h"

using namespace crossdesk::capture;
using crossdesk::CaptureMode;

namespace {

// The system headers on macOS have types of the same names.
using crossdesk::capture::Point;
using crossdesk::capture::Rect;
using Effects = OverlayModel::Effects;

bool Has(const Effects& effects, Effect effect) {
  return std::find(effects.begin(), effects.end(), effect) != effects.end();
}

OverlayModel::Config Screen(CaptureMode mode = CaptureMode::Screenshot, double scale = 1.0) {
  OverlayModel::Config config;
  config.width = 1920;
  config.height = 1080;
  config.scale = scale;
  config.mode = mode;
  for (const auto& language : TranslateLanguages()) {
    config.languages.push_back(language.short_name);
    config.language_tips.push_back(language.name);
  }
  config.sample = [](const Rect&) { return 0xFF112233u; };
  return config;
}

Effects Drag(OverlayModel& m, Point a, Point b, int steps = 3) {
  m.MouseDown(a);
  for (int i = 1; i <= steps; ++i) {
    m.MouseMove({a.x + (b.x - a.x) * i / steps, a.y + (b.y - a.y) * i / steps});
  }
  return m.MouseUp(b);
}

Rect Find(const OverlayModel& m, Control control, int value = 0) {
  for (const Bar& bar : m.Bars()) {
    for (const BarItem& item : bar.items) {
      if (item.control == control && item.value == value) return item.rect;
    }
  }
  return {};
}

bool Shown(const OverlayModel& m, Control control) { return Find(m, control).w > 0.0; }

Effects Click(OverlayModel& m, Control control, int value = 0) {
  const Rect r = Find(m, control, value);
  assert(r.w > 0.0);
  m.MouseMove(r.Center());
  Effects effects = m.MouseDown(r.Center());
  const Effects up = m.MouseUp(r.Center());
  effects.insert(effects.end(), up.begin(), up.end());
  return effects;
}

Effects Pick(OverlayModel& m, Tool tool) { return Click(m, Control::ToolButton, static_cast<int>(tool)); }

void TestSelecting() {
  OverlayModel m(Screen());
  assert(!m.HasSelection() && !m.Editing() && m.ShowsMagnifier());
  assert(Drag(m, {900, 700}, {300, 200}).empty());  // drawn towards the top left
  assert(m.Editing() && m.Selection() == (Rect{300, 200, 600, 500}) && !m.ShowsMagnifier());
  // Every edge and corner can be dragged, and nothing leaves the screen.
  Drag(m, {900, 450}, {1000, 460});
  assert(m.Selection() == (Rect{300, 200, 700, 500}));
  Drag(m, {300, 200}, {250, 150});
  assert(m.Selection() == (Rect{250, 150, 750, 550}));
  Drag(m, {600, 400}, {-5000, -5000});
  assert(m.Selection().x == 0 && m.Selection().y == 0 && m.Selection().w == 750);
  Drag(m, {300, 300}, {5000, 5000});
  assert(m.Selection().Right() == 1920 && m.Selection().Bottom() == 1080);
  // Past the opposite edge it turns around instead of becoming negative.
  Drag(m, {m.Selection().x, 800}, {5000, 800});
  assert(m.Selection().w >= 10 && m.Selection().Right() <= 1920);

  // A stray click beside the selection keeps it and the drawings.
  OverlayModel n(Screen());
  Drag(n, {300, 200}, {900, 700});
  Pick(n, Tool::Rectangle);
  Drag(n, {400, 300}, {500, 400});
  Drag(n, {1200, 100}, {1201, 100});
  assert(n.Selection() == (Rect{300, 200, 600, 500}) && n.Annotations().size() == 1);
  assert(n.ActiveTool() == Tool::Rectangle);
  // A real one replaces both.
  Drag(n, {1000, 100}, {1400, 400});
  assert(n.Annotations().empty() && n.ActiveTool() == Tool::None);
  // The first click without a drag selects nothing.
  OverlayModel e(Screen());
  Drag(e, {50, 500}, {52, 501});
  assert(!e.HasSelection() && !e.Editing());
  assert(Has(e.RightClick(), Effect::Close) && Has(e.Escape(), Effect::Close));
}

void TestBarsStayOnTheScreen() {
  for (const double scale : {1.0, 1.25, 1.5, 2.0}) {
    for (const Rect r : {Rect{300, 200, 600, 400}, Rect{0, 0, 1920, 1080}, Rect{0, 0, 100, 80},
                         Rect{1800, 1000, 120, 80}, Rect{10, 700, 1900, 370}}) {
      OverlayModel m(Screen(CaptureMode::Screenshot, scale));
      Drag(m, {r.x, r.y}, {r.Right(), r.Bottom()});
      if (!m.Editing()) continue;  // began on the tabs
      Pick(m, Tool::Pen);
      Click(m, Control::Translate);
      const auto bars = m.Bars();
      assert(bars.size() == 4);
      for (size_t i = 0; i < bars.size(); ++i) {
        const Rect& b = bars[i].rect;
        assert(b.y >= 0 && b.Bottom() <= 1080);
        assert(b.x >= 0 && b.Right() <= 1920);
        for (const BarItem& item : bars[i].items) {
          assert(item.rect.x >= b.x && item.rect.Right() <= b.Right() + 1e-6);
          assert(item.rect.y >= b.y - 1e-6 && item.rect.Bottom() <= b.Bottom() + 1e-6);
        }
        for (size_t k = 1; k < i; ++k) {
          const Rect& o = bars[k].rect;
          assert(b.x >= o.Right() || o.x >= b.Right() || b.y >= o.Bottom() || o.y >= b.Bottom());
        }
      }
    }
  }
}

// Translations are longer than the Chinese texts. Nothing may overlap or leave the
// screen because of that.
void TestBarsInEveryLanguage() {
  auto& language = crossdesk::localization::CurrentLanguage();
  const auto width = [](const std::string& text, double font, bool bold) {
    double units = 0.0;
    for (const char32_t c : DecodeUtf8(text)) units += c >= 0x2E80 ? 1.0 : 0.56;
    return units * font * (bold ? 1.05 : 1.0);
  };
  for (int i = 0; i < 13; ++i) {
    if (i == 10) continue;  // "same as the system"
    language = i;
    for (const CaptureMode mode : {CaptureMode::OcrExtract, CaptureMode::Translate}) {
      OverlayModel::Config config = Screen(mode, 1.5);
      config.languages.clear();
      for (const auto& target : TranslateLanguages()) {
        config.languages.push_back(crossdesk::localization::Tr(target.short_name));
      }
      config.measure = width;
      OverlayModel m(config);
      Drag(m, {300, 300}, {1500, 800});
      if (mode == CaptureMode::OcrExtract) {
        m.SetText(m.Request(), {{"Some text", 0.1, 0.1, 0.5, 0.1}}, "");
        m.SelectAllText();
      } else {
        m.SetTranslateStatus(m.Request(), crossdesk::localization::Tr("翻译失败，请检查网络"));
      }
      for (const Bar& bar : m.Bars()) {
        assert(bar.rect.x >= 0.0 && bar.rect.Right() <= config.width);
        double end = bar.rect.x;
        for (const BarItem& item : bar.items) {
          assert(item.rect.x >= end - 1e-6);
          end = item.rect.Right();
          if (item.label.empty()) continue;
          const double font = item.control == Control::Status ? 12.0 : item.control == Control::ModeTab ? 14.0 : 12.5;
          assert(width(item.label, font, item.control != Control::Status) * 1.5 <= item.rect.w + 1e-6);
        }
        assert(end <= bar.rect.Right() + 1e-6);
      }
    }
  }
  language = 0;
}

void TestDrawing() {
  OverlayModel m(Screen());
  Drag(m, {300, 200}, {900, 700});
  Pick(m, Tool::Arrow);
  Click(m, Control::ColorDot, 2);
  Drag(m, {400, 300}, {600, 500});
  assert(m.Annotations().size() == 1 && m.Annotations()[0].color == OverlayModel::kPalette[2]);
  assert(m.Annotations()[0].end.x == 600 && m.Annotations()[0].width == 3.5);
  Drag(m, {400, 300}, {400, 300});  // a click draws nothing
  assert(m.Annotations().size() == 1);
  // The edges can still be dragged with a tool.
  Drag(m, {900, 450}, {950, 450});
  assert(m.Selection().w == 650 && m.Annotations().size() == 1);
  // Text: an input is opened, and what was typed is taken over before copying.
  Pick(m, Tool::Text);
  assert(Has(m.MouseDown({500, 400}), Effect::BeginText));
  m.MouseUp({500, 400});
  assert(m.TextOrigin().x == 500);
  const Effects copy = m.Enter();
  assert(copy.size() == 2 && copy[0] == Effect::EndText && copy[1] == Effect::Copy);
  m.AddText("");
  m.AddText("备注");
  assert(m.Annotations().size() == 2 && m.Annotations()[1].text == "备注");
  m.Undo();
  m.Undo();
  m.Undo();
  assert(m.Annotations().empty());
}

void TestMosaicAndSlider() {
  for (double side = 24; side <= 160; ++side) {
    for (const double scale : {1.0, 1.5, 2.0}) {
      const double block = MosaicBlock(side * scale, scale);
      assert(block >= 8 * scale - 1e-9 && block <= 27 * scale);
    }
  }
  OverlayModel m(Screen());
  Drag(m, {300, 200}, {900, 700});
  assert(!m.Wheel(1) && !Shown(m, Control::Slider));
  Pick(m, Tool::Mosaic);
  assert(m.MosaicSide() == 48);
  const Rect track = m.SliderTrack([&] {
    for (const Bar& bar : m.Bars())
      for (const BarItem& item : bar.items)
        if (item.control == Control::Slider) return item;
    return BarItem{};
  }());
  m.MouseDown({track.x + track.w / 2, track.y});
  assert(m.ShowsSizeSample() && m.MosaicSide() > 55 && m.MosaicSide() < 70);
  double before = 0;
  for (int i = 0; i <= 20; ++i) {
    m.MouseMove({track.x + track.w * i / 20, 0});  // the hand need not stay on it
    assert(m.MosaicSide() >= before);
    before = m.MosaicSide();
  }
  assert(before == 160);
  m.MouseMove({-500, 0});
  assert(m.MosaicSide() == 24);
  m.MouseMove({track.x + track.w * 0.8, 0});
  assert(Has(m.MouseUp({0, 0}), Effect::SizesChanged) && !m.ShowsSizeSample());
  const double side = m.MosaicSide();

  // One fast stroke covers a band as wide as the brush without a gap.
  m.MouseDown({400, 450});
  m.MouseMove({800, 450});
  m.MouseUp({800, 450});
  const Annotation& stroke = m.Annotations().back();
  const double block = MosaicBlock(stroke.mosaic_side, 1.0);
  for (double x = 400; x <= 800; x += 1) {
    for (double y = 450 - side / 2 + block; y <= 450 + side / 2 - block; y += 1) {
      assert(stroke.cells.count({static_cast<int>(std::floor(x / block)),
                                 static_cast<int>(std::floor(y / block))}));
    }
  }
  assert(stroke.cells.begin()->second == 0xFF112233u);
  assert(m.Covers().size() == 1);

  m.MouseMove({600, 400});
  assert(m.Wheel(-1) && m.MosaicSide() < side && m.ShowsBrush());
  const double width = m.LineWidth();
  Pick(m, Tool::Rectangle);
  assert(m.Wheel(1) && m.LineWidth() > width);
  m.SizeChosen();
  Pick(m, Tool::Rectangle);  // off again
  assert(m.ActiveTool() == Tool::None && !m.Wheel(1));
  Pick(m, Tool::Text);
  assert(!m.Wheel(1) && !Shown(m, Control::Slider));
  // Very many small steps of a precise wheel add up.
  Pick(m, Tool::Mosaic);
  const double start = m.MosaicSide();
  for (int i = 0; i < 40; ++i) m.Wheel(0.05);
  assert(m.MosaicSide() > start * 1.1);
}

std::vector<OcrBlock> Lines() {
  return {{"Hello big world", .1, .1, .6, .05}, {"第二行，文字", .1, .3, .6, .05}};
}

void TestExtracting() {
  OverlayModel m(Screen(CaptureMode::OcrExtract));
  assert(Has(Drag(m, {300, 200}, {900, 700}), Effect::RecognizeForExtract));
  assert(m.Extracting() && m.Editing());
  assert(Has(m.Enter(), Effect::Beep));  // nothing to copy yet
  const uint64_t request = m.Request();
  m.SetText(request - 1, Lines(), "");
  assert(!m.HasText());
  m.SetText(request, Lines(), "");
  assert(m.HasText() && m.TextToCopy() == "Hello big world\n第二行，文字");
  assert(Has(m.Enter(), Effect::CopyText));

  // Drag over the first line only, and from the margin beside it.
  Drag(m, {310, 262}, {890, 262});
  assert(m.TextToCopy() == "Hello big world");
  assert(m.PointerAt({500, 262}) == OverlayModel::Pointer::Text);
  assert(m.PointerAt({899, 500}) == OverlayModel::Pointer::SizeWE);
  m.MouseDown({370, 262}, 2);
  m.MouseUp({370, 262});
  assert(m.TextToCopy() == "Hello");
  m.MouseDown({400, 362}, 2);
  m.MouseUp({400, 362});
  assert(m.TextToCopy() == "第二行");
  m.MouseDown({370, 262}, 3);
  m.MouseUp({370, 262});
  assert(m.TextToCopy() == "Hello big world");
  m.SelectAllText();
  assert(m.TextToCopy() == "Hello big world\n第二行，文字");

  // Changing the selection reads again; what comes for the old one is ignored.
  assert(Has(Drag(m, {900, 450}, {1000, 450}), Effect::RecognizeForExtract));
  m.SetText(request, Lines(), "");
  assert(!m.HasText());
  m.SetText(m.Request(), {}, "");
  assert(!m.HasText() && Has(Click(m, Control::Done), Effect::Beep));
  // A stray click beside it reads again as well, as the text was given up.
  assert(Has(Drag(m, {1300, 150}, {1300, 150}), Effect::RecognizeForExtract));
  // Drawing ends it.
  m.SetText(m.Request(), Lines(), "");
  Pick(m, Tool::Pen);
  assert(!m.Extracting() && !m.HasText());
  assert(Has(Click(m, Control::Extract), Effect::RecognizeForExtract) && m.ActiveTool() == Tool::None);
  assert(Click(m, Control::Extract).empty() && !m.Extracting() && m.Editing());
}

void TestTranslating() {
  OverlayModel m(Screen());
  Drag(m, {300, 200}, {900, 700});
  assert(Has(Click(m, Control::Translate), Effect::RecognizeForTranslate));
  assert(m.Enter() == Effects{Effect::Beep});  // would copy the untranslated picture
  assert(m.SaveKey() == Effects{Effect::Beep});
  assert(m.SetParagraphs(m.Request(), "") == Effects{Effect::TranslateParagraphs});
  const uint64_t first = m.Request();
  assert(Has(Click(m, Control::Language, 4), Effect::TranslateParagraphs));  // not read again
  m.SetTranslated(first, "late");
  assert(!m.ShowsTranslation());
  m.SetTranslated(m.Request(), "已译为 日本語");
  assert(m.ShowsTranslation() && Has(m.Enter(), Effect::Copy));
  // While it is moved the result does not fit; a click alone changes nothing.
  m.MouseDown({600, 450});
  m.MouseMove({600, 450});
  assert(m.MouseUp({600, 450}).empty() && m.ShowsTranslation());
  m.MouseDown({600, 450});
  m.MouseMove({650, 450});
  assert(!m.ShowsTranslation());
  assert(Has(m.MouseUp({650, 450}), Effect::RecognizeForTranslate) && !m.ShowsTranslation());
  // Failure: back to the picture, and it can be copied.
  assert(m.SetParagraphs(m.Request(), "没有识别到文字").empty());
  assert(Has(m.Enter(), Effect::Copy));
  // Extracting and translating exclude each other.
  Click(m, Control::Extract);
  assert(m.Extracting() && !m.Translating());
  m.SetText(m.Request(), Lines(), "");
  assert(Has(Click(m, Control::TranslateText), Effect::RecognizeForTranslate));
  assert(m.Translating() && !m.Extracting());
}

void TestModes() {
  OverlayModel record(Screen(CaptureMode::ScreenRecord));
  assert(Drag(record, {300, 200}, {900, 700}) == Effects{Effect::Record});
  OverlayModel scroll(Screen(CaptureMode::LongScreenshot));
  assert(Drag(scroll, {300, 200}, {900, 700}) == Effects{Effect::LongScreenshot});
  OverlayModel whole(Screen());
  whole.SelectScreen();
  assert(whole.Editing() && whole.Selection().w == 1920);
  // Tabs work before and after selecting.
  OverlayModel m(Screen());
  assert(Click(m, Control::ModeTab, static_cast<int>(CaptureMode::Translate)).empty());
  assert(!m.HasSelection());
  assert(Has(Drag(m, {300, 200}, {900, 700}), Effect::RecognizeForTranslate));
  Click(m, Control::ModeTab, static_cast<int>(CaptureMode::Screenshot));
  assert(!m.Translating() && m.Editing());
  assert(Click(m, Control::ModeTab, static_cast<int>(CaptureMode::ScreenRecord)) ==
         Effects{Effect::Record});
}

void TestTranslationHelpers() {
  assert(DetectDefaultTargetLanguage("Hello world") == "zh-CN");
  assert(DetectDefaultTargetLanguage("会议改到周五") == "en");
  // Chinese with English names, and English with a Chinese one.
  assert(DetectDefaultTargetLanguage("用 Microsoft Visual Studio Code 打开") == "en");
  assert(DetectDefaultTargetLanguage("请打开 Settings 里的 Language 选项") == "en");
  assert(DetectDefaultTargetLanguage("Don't forget the meeting with 张伟 at the office tomorrow") == "zh-CN");
  assert(DetectDefaultTargetLanguage("会議は金曜日に変更されました") == "zh-CN");
  assert(DetectDefaultTargetLanguage("회의가 변경되었습니다") == "zh-CN");
  assert(DetectDefaultTargetLanguage("12345") == "zh-CN" && DetectDefaultTargetLanguage("") == "zh-CN");
  assert(ResolveTargetLanguage("ja", "你好") == "ja" && ResolveTargetLanguage("auto", "你好") == "en");
  // Whichever of the two was chosen once, nobody has to switch between them.
  for (const char* chosen : {"auto", "en", "zh-CN"}) {
    assert(ResolveTargetLanguage(chosen, "会议改到周五") == "en");
    assert(ResolveTargetLanguage(chosen, "用 Microsoft Visual Studio Code 打开") == "en");
    assert(ResolveTargetLanguage(chosen, "The meeting was moved to Friday") == "zh-CN");
    assert(ResolveTargetLanguage(chosen, "meeting") == "zh-CN");
    assert(ResolveTargetLanguage(chosen, "Don't forget the meeting with 张伟 at the office tomorrow") == "zh-CN");
  }
  // Another language still goes where it was sent to.
  for (const char* foreign : {"Le document est dans la salle", "Das ist nicht gut", "Besprechung für morgen",
                              "会議は金曜日に変更されました", "회의가 변경되었습니다", "Встреча перенесена"}) {
    assert(ResolveTargetLanguage("en", foreign) == "en" && ResolveTargetLanguage("zh-CN", foreign) == "zh-CN");
    assert(ResolveTargetLanguage("auto", foreign) == "zh-CN");
  }
  assert(ResolveTargetLanguage("ko", "The meeting") == "ko" && ResolveTargetLanguage("zh-TW", "会议") == "zh-TW");
  assert(ResolveTargetLanguage("en", "12345") == "en" && ResolveTargetLanguage("zh-CN", "") == "zh-CN");
  assert(TranslateLanguageIndex("en") == 3 && TranslateLanguageIndex("xx") == 0);
  assert(DecodeUtf8("a你😀") == U"a你😀");
  assert(DecodeUtf8("a\xFF\xE4\xBD") == U"a\uFFFD\uFFFD\uFFFD");
  assert(EscapeQuery("a b&c=你") == "a%20b%26c%3D%E4%BD%A0");
  assert(ParseGoogleTranslation(R"([[["你好，","Hello, "],["世界","world"],[null,null,"x"]],null,"en"])") ==
         "你好，世界");
  assert(ParseGoogleTranslation("<html>").empty() && ParseGoogleTranslation("[]").empty());
  assert(ParseMyMemoryTranslation(
             R"({"responseData":{"translatedText":"你好"},"responseStatus":200})") == "你好");
  assert(ParseMyMemoryTranslation(
             R"({"responseData":{"translatedText":"QUERY LENGTH LIMIT"},"responseStatus":"403"})").empty());
  assert(ParseMyMemoryTranslation("oops").empty());
  assert(SplitTranslatedLines("一\r\n二", 3) == (std::vector<std::string>{"一", "二", ""}));
  assert(SplitTranslatedLines("一\n二\n三", 2).size() == 2);
}

void TestHotkeys() {
  WinHotkey h = ParseWinHotkey("Ctrl+Shift+A");
  assert(h.modifiers == (WinHotkey::kControl | WinHotkey::kShift) && h.key == 'A');
  h = ParseWinHotkey("ctrl+alt+d");
  assert(h.modifiers == (WinHotkey::kControl | WinHotkey::kAlt) && h.key == 'D');
  assert(ParseWinHotkey("F5").key == 0x74 && ParseWinHotkey("PrintScreen").key == 0x2C);
  for (const char* bad : {"", "A", "Shift+A", "Ctrl+", "Ctrl+Shift", "Ctrl+A+B", "Ctrl+Nope", "F12",
                          "Cmd+Shift+A"}) {
    assert(!ParseWinHotkey(bad).Valid());
  }
  for (const char* spec : {"Ctrl+Shift+A", "Ctrl+Alt+D", "Alt+F3", "Ctrl+Win+Space", "Ctrl+/", "Ctrl+`"}) {
    const WinHotkey one = ParseWinHotkey(spec);
    assert(one.Valid() && FormatWinHotkey(one.modifiers, one.key) == spec);
  }
  assert(FormatWinHotkey(0, 'A').empty() && FormatWinHotkey(WinHotkey::kControl, 0x11).empty());
  assert(WinHotkeyLabel("Ctrl+Shift+A") == "Ctrl + Shift + A" && WinHotkeyLabel("") == "未设置");
}

}  // namespace

int main() {
  crossdesk::localization::CurrentLanguage() = 0;
  TestSelecting();
  TestBarsStayOnTheScreen();
  TestBarsInEveryLanguage();
  TestDrawing();
  TestMosaicAndSlider();
  TestExtracting();
  TestTranslating();
  TestModes();
  TestTranslationHelpers();
  TestHotkeys();
  std::cout << "overlay model test PASSED!\n";
  return 0;
}
