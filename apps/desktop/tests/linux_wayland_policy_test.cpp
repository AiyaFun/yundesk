#include "platform/linux/headless/desktop_session_selection.h"
#include "platform/linux/headless/wayland_headless_policy.h"

#include <iostream>
#include <vector>

namespace {

bool Expect(bool cond, const char* msg) {
  if (cond) return true;
  std::cerr << "FAIL: " << msg << "\n";
  return false;
}

}  // namespace

int main() {
  using namespace crossdesk;
  bool ok = true;

  // 1. Wayland socket validation
  ok &= Expect(IsValidWaylandSocketName("wayland-0"), "wayland-0 must be valid");
  ok &= Expect(IsValidWaylandSocketName("wayland-12"), "wayland-12 must be valid");
  ok &= Expect(!IsValidWaylandSocketName("wayland-0.lock"),
               "wayland-0.lock must be rejected");
  ok &= Expect(!IsValidWaylandSocketName("wayland-"),
               "bare wayland- must be rejected");
  ok &= Expect(!IsValidWaylandSocketName(":0"),
               "X11 display must not match Wayland socket");

  // 2. Compositor detection
  ok &= Expect(DetectWaylandCompositorFromEnv("sig123", "", "") ==
                   WaylandCompositorKind::Hyprland,
               "HYPRLAND_INSTANCE_SIGNATURE must detect Hyprland");
  ok &= Expect(DetectWaylandCompositorFromEnv("", "/run/user/1000/sway.sock", "") ==
                   WaylandCompositorKind::Sway,
               "SWAYSOCK must detect Sway");
  ok &= Expect(DetectWaylandCompositorFromEnv("", "", "ubuntu:GNOME") ==
                   WaylandCompositorKind::Gnome,
               "XDG_CURRENT_DESKTOP=ubuntu:GNOME must detect Gnome");
  ok &= Expect(DetectWaylandCompositorFromEnv("", "", "KDE") ==
                   WaylandCompositorKind::Kde,
               "XDG_CURRENT_DESKTOP=KDE must detect Kde");

  // 3. Headless virtual output provisioning plan for Hyprland & Sway
  int w = 0, h = 0;
  ok &= Expect(ParseHeadlessGeometrySpec("2560x1440", w, h) && w == 2560 && h == 1440,
               "2560x1440 must parse cleanly");
  ok &= Expect(!ParseHeadlessGeometrySpec("1921x1080", w, h),
               "odd width must be rejected");

  const auto hypr_plan =
      BuildWaylandVirtualOutputPlan(WaylandCompositorKind::Hyprland, 2560, 1440);
  ok &= Expect(hypr_plan.supported && hypr_plan.create_program == "hyprctl" &&
                   hypr_plan.mode_args.find("2560x1440") != std::string::npos,
               "Hyprland virtual output plan mismatch");

  const auto sway_plan =
      BuildWaylandVirtualOutputPlan(WaylandCompositorKind::Sway, 1920, 1080);
  ok &= Expect(sway_plan.supported && sway_plan.create_program == "swaymsg" &&
                   sway_plan.mode_args.find("1920x1080") != std::string::npos,
               "Sway virtual output plan mismatch");

  // 4. Wayland + X11 session selection priority
  std::vector<DesktopLoginSession> sessions = {
      {":0", false, false, false, false, DesktopSessionProtocol::X11},
      {"wayland-0", false, true, true, false, DesktopSessionProtocol::Wayland},
  };
  std::vector<std::string> available = {":0", "wayland-0"};
  const auto picked = SelectDesktopSession(available, sessions);
  ok &= Expect(picked.has_value() && available[*picked] == "wayland-0",
               "Active primary Wayland session must win over inactive X11 session");

  if (!ok) return 1;
  std::cout << "linux_wayland_policy_test passed\n";
  return 0;
}
