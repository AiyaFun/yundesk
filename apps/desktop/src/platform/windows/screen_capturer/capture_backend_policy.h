/*
 * @Author: DI JUNKUN
 * @Date: 2026-09-23
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _CAPTURE_BACKEND_POLICY_H_
#define _CAPTURE_BACKEND_POLICY_H_

#include <array>
#include <cstddef>
#include <cstdint>

#include "screen_capture_method.h"

namespace crossdesk {

inline constexpr uint32_t kMicrosoftPciVendorId = 0x1414u;
inline constexpr uint32_t kMicrosoftBasicRenderDeviceId = 0x008Cu;

struct WindowsAdapterSummary {
  uint32_t vendor_id = 0;
  uint32_t device_id = 0;
  bool is_software = false;
  uint32_t attached_outputs = 0;
};

inline constexpr bool IsSoftwareOrBasicRenderAdapter(uint32_t vendor_id,
                                                     uint32_t device_id,
                                                     bool is_software_flag = false) {
  return is_software_flag ||
         (vendor_id == kMicrosoftPciVendorId &&
          device_id == kMicrosoftBasicRenderDeviceId);
}

inline constexpr bool HasHardwareDisplayAdapter(
    const WindowsAdapterSummary* adapters, std::size_t count) {
  if (!adapters || count == 0) return false;
  for (std::size_t i = 0; i < count; ++i) {
    if (adapters[i].vendor_id != 0 &&
        !IsSoftwareOrBasicRenderAdapter(adapters[i].vendor_id,
                                        adapters[i].device_id,
                                        adapters[i].is_software)) {
      return true;
    }
  }
  return false;
}

inline constexpr bool HasDuplicableHardwareOutput(
    const WindowsAdapterSummary* adapters, std::size_t count) {
  if (!adapters || count == 0) return false;
  for (std::size_t i = 0; i < count; ++i) {
    if (adapters[i].attached_outputs > 0 && adapters[i].vendor_id != 0 &&
        !IsSoftwareOrBasicRenderAdapter(adapters[i].vendor_id,
                                        adapters[i].device_id,
                                        adapters[i].is_software)) {
      return true;
    }
  }
  return false;
}

struct WindowsCapturePolicyInput {
  bool prefer_closed_panel_gdi = false;
  bool headless_without_virtual_display = false;
  bool has_hardware_display_adapter = true;
  bool has_duplicable_hardware_output = true;
};

inline constexpr bool PreferGdiCapture(const WindowsCapturePolicyInput& input) {
  return input.prefer_closed_panel_gdi ||
         input.headless_without_virtual_display ||
         !input.has_hardware_display_adapter ||
         !input.has_duplicable_hardware_output;
}

// Suppresses futile usbmmidd indirect-display provisioning loops on GPU-less
// cloud VMs (Microsoft Basic Render Driver only) where GDI already captures
// the desktop at 0 ms startup without driver churn, unless explicitly forced.
inline constexpr bool ShouldProvisionWindowsVirtualDisplay(
    bool headless_needed,
    bool has_hardware_display_adapter,
    bool force_headless_for_testing = false) {
  if (!headless_needed) return false;
  if (force_headless_for_testing) return true;
  return has_hardware_display_adapter;
}

inline constexpr std::array<ScreenCaptureMethod, 3> WindowsCaptureBackendOrder(
    bool prefer_gdi = false) {
  if (prefer_gdi)
    return {ScreenCaptureMethod::Gdi, ScreenCaptureMethod::Dxgi,
            ScreenCaptureMethod::Wgc};
  return {ScreenCaptureMethod::Dxgi, ScreenCaptureMethod::Wgc,
          ScreenCaptureMethod::Gdi};
}

inline constexpr std::array<ScreenCaptureMethod, 3> WindowsCaptureBackendOrder(
    const WindowsCapturePolicyInput& input) {
  return WindowsCaptureBackendOrder(PreferGdiCapture(input));
}

}  // namespace crossdesk

#endif
