#include "platform/windows/screen_capturer/capture_backend_policy.h"
#include "windows_gpu_adapter_policy.h"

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
  bool ok = true;

  // 1. Microsoft Basic Render Driver (0x1414:0x008C) classification
  ok &= Expect(crossdesk::IsSoftwareOrBasicRenderAdapter(0x1414, 0x008C, false),
               "0x1414:0x008C must be detected as Basic Render Driver");
  ok &= Expect(crossdesk::IsSoftwareOrBasicRenderAdapter(0x8086, 0x3E9B, true),
               "DXGI_ADAPTER_FLAG_SOFTWARE must be detected as software");
  ok &= Expect(!crossdesk::IsSoftwareOrBasicRenderAdapter(0x10DE, 0x2684, false),
               "NVIDIA hardware GPU must not be treated as software");

  // 2. Pure GPU-less Windows VM -> 0 ms GDI-first capture & suppress usbmmidd churn
  {
    const crossdesk::WindowsAdapterSummary vm_adapters[] = {
        {0x1414, 0x008C, true, 1},
    };
    ok &= Expect(!crossdesk::HasHardwareDisplayAdapter(vm_adapters, 1),
                 "Basic Render only VM must report no hardware display adapter");
    ok &= Expect(!crossdesk::HasDuplicableHardwareOutput(vm_adapters, 1),
                 "Basic Render output must not be marked hardware-duplicable");

    crossdesk::WindowsCapturePolicyInput policy{};
    policy.has_hardware_display_adapter = false;
    policy.has_duplicable_hardware_output = false;
    const auto order = crossdesk::WindowsCaptureBackendOrder(policy);
    ok &= Expect(order[0] == crossdesk::ScreenCaptureMethod::Gdi,
                 "GPU-less VM must select GDI first (0 ms startup)");
    ok &= Expect(!crossdesk::ShouldProvisionWindowsVirtualDisplay(true, false, false),
                 "GPU-less VM must suppress usbmmidd provisioning unless forced");
    ok &= Expect(crossdesk::ShouldProvisionWindowsVirtualDisplay(true, false, true),
                 "CROSSDESK_FORCE_HEADLESS=1 override must still be respected");
  }

  // 3. Hardware GPU workstation with attached monitor -> DXGI first
  {
    const crossdesk::WindowsAdapterSummary hw_adapters[] = {
        {0x10DE, 0x2684, false, 1},
        {0x1414, 0x008C, true, 0},
    };
    ok &= Expect(crossdesk::HasHardwareDisplayAdapter(hw_adapters, 2),
                 "Workstation with NVIDIA + fallback WARP must detect hardware GPU");
    ok &= Expect(crossdesk::HasDuplicableHardwareOutput(hw_adapters, 2),
                 "Attached hardware output must be detected");

    crossdesk::WindowsCapturePolicyInput policy{};
    policy.has_hardware_display_adapter = true;
    policy.has_duplicable_hardware_output = true;
    const auto order = crossdesk::WindowsCaptureBackendOrder(policy);
    ok &= Expect(order[0] == crossdesk::ScreenCaptureMethod::Dxgi,
                 "Hardware workstation must select DXGI first");
    ok &= Expect(crossdesk::ShouldProvisionWindowsVirtualDisplay(true, true, false),
                 "Headless hardware GPU host must provision virtual display");
  }

  // 4. MiniRTC hardware video encoder gate on GPU-less VM
  {
    const minirtc::WinDisplayAdapterDesc vm_only[] = {{0x1414, 0x008C, true}};
    ok &= Expect(!minirtc::HasUsableWindowsHardwareEncoderAdapter(vm_only, 1),
                 "MiniRTC must bypass hardware encoder init on Basic Render VM");

    const minirtc::WinDisplayAdapterDesc amd_plus_warp[] = {
        {0x1002, 0x744C, false},
        {0x1414, 0x008C, true},
    };
    ok &= Expect(minirtc::HasUsableWindowsHardwareEncoderAdapter(amd_plus_warp, 2),
                 "MiniRTC must enable hardware encoder when real GPU is present");
  }

  if (!ok) return 1;
  std::cout << "windows_gpu_fallback_policy_test passed\n";
  return 0;
}
