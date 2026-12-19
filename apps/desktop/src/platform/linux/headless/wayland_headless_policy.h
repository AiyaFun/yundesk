/*
 * Clean-room Linux Pure Wayland Headless & Compositor Virtual Output Policy
 * Licensed under GPL-3.0-only.
 */

#ifndef _YUNDESK_WAYLAND_HEADLESS_POLICY_H_
#define _YUNDESK_WAYLAND_HEADLESS_POLICY_H_

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace crossdesk {

enum class WaylandCompositorKind {
  Unknown,
  Hyprland,
  Sway,
  WlrootsGeneric,
  Weston,
  Gnome,
  Kde,
};

inline bool IsValidWaylandSocketName(std::string_view filename) {
  if (filename.size() < 9 || filename.substr(0, 8) != "wayland-") {
    return false;
  }
  if (filename.size() > 5 &&
      filename.substr(filename.size() - 5) == ".lock") {
    return false;
  }
  const std::string_view suffix = filename.substr(8);
  for (char c : suffix) {
    if (!std::isdigit(static_cast<unsigned char>(c))) return false;
  }
  return !suffix.empty();
}

inline WaylandCompositorKind DetectWaylandCompositorFromEnv(
    std::string_view hyprland_sig,
    std::string_view sway_sock,
    std::string_view xdg_current_desktop) {
  if (!hyprland_sig.empty()) return WaylandCompositorKind::Hyprland;
  if (!sway_sock.empty()) return WaylandCompositorKind::Sway;

  std::string lower;
  lower.reserve(xdg_current_desktop.size());
  for (char c : xdg_current_desktop) {
    lower.push_back(
        static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  if (lower.find("hyprland") != std::string::npos) {
    return WaylandCompositorKind::Hyprland;
  }
  if (lower.find("sway") != std::string::npos) {
    return WaylandCompositorKind::Sway;
  }
  if (lower.find("weston") != std::string::npos) {
    return WaylandCompositorKind::Weston;
  }
  if (lower.find("gnome") != std::string::npos) {
    return WaylandCompositorKind::Gnome;
  }
  if (lower.find("kde") != std::string::npos ||
      lower.find("plasma") != std::string::npos) {
    return WaylandCompositorKind::Kde;
  }
  if (lower.find("wlroots") != std::string::npos ||
      lower.find("labwc") != std::string::npos ||
      lower.find("wayfire") != std::string::npos) {
    return WaylandCompositorKind::WlrootsGeneric;
  }
  return WaylandCompositorKind::Unknown;
}

inline bool ParseHeadlessGeometrySpec(std::string_view size_spec,
                                      int& out_width,
                                      int& out_height) {
  const auto x_pos = size_spec.find('x');
  if (x_pos == std::string_view::npos || x_pos == 0 ||
      x_pos + 1 >= size_spec.size()) {
    return false;
  }
  auto parse_dim = [](std::string_view part, int& val) {
    int acc = 0;
    for (char c : part) {
      if (c < '0' || c > '9') return false;
      acc = acc * 10 + (c - '0');
      if (acc > 8192) return false;
    }
    if (acc < 320 || (acc % 2) != 0) return false;
    val = acc;
    return true;
  };
  int w = 0, h = 0;
  if (!parse_dim(size_spec.substr(0, x_pos), w) ||
      !parse_dim(size_spec.substr(x_pos + 1), h)) {
    return false;
  }
  out_width = w;
  out_height = h;
  return true;
}

struct VirtualOutputProvisionPlan {
  bool supported = false;
  std::string create_program;
  std::string create_args;
  std::string mode_program;
  std::string mode_args;
};

inline VirtualOutputProvisionPlan BuildWaylandVirtualOutputPlan(
    WaylandCompositorKind kind,
    int width = 1920,
    int height = 1080) {
  VirtualOutputProvisionPlan plan;
  const int safe_w = std::clamp(width & ~1, 320, 8192);
  const int safe_h = std::clamp(height & ~1, 320, 8192);
  const std::string res = std::to_string(safe_w) + "x" + std::to_string(safe_h);

  if (kind == WaylandCompositorKind::Hyprland) {
    plan.supported = true;
    plan.create_program = "hyprctl";
    plan.create_args = "output create headless YUNDESK";
    plan.mode_program = "hyprctl";
    plan.mode_args = "keyword monitor YUNDESK," + res + "@60,auto,1";
  } else if (kind == WaylandCompositorKind::Sway) {
    plan.supported = true;
    plan.create_program = "swaymsg";
    plan.create_args = "create_output";
    plan.mode_program = "swaymsg";
    plan.mode_args = "output HEADLESS-1 resolution " + res;
  }
  return plan;
}

}  // namespace crossdesk

#endif
