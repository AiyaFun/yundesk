#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "platform/windows/host_power.h"

#include <Windows.h>

#ifndef PBT_APMSUSPEND
#define PBT_APMSUSPEND 0x0004
#endif
#ifndef PBT_APMRESUMESUSPEND
#define PBT_APMRESUMESUSPEND 0x0007
#endif
#ifndef PBT_APMRESUMEAUTOMATIC
#define PBT_APMRESUMEAUTOMATIC 0x0012
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

#include <atomic>
#include <mutex>
#include <utility>

#include "rd_log.h"

namespace crossdesk {
namespace {

constexpr ULONGLONG kRefreshIntervalMs = 30000;
constexpr ULONGLONG kClockSuspendGapThresholdMs = 3000;
constexpr ULONG kDeviceNotifyCallback = 2;  // DEVICE_NOTIFY_CALLBACK

using WinDeviceNotifyCallbackRoutine = ULONG(CALLBACK*)(PVOID context,
                                                        ULONG type,
                                                        PVOID setting);

struct WinDeviceNotifySubscribeParameters {
  WinDeviceNotifyCallbackRoutine callback;
  PVOID context;
};

using PowerRegisterSuspendResumeNotificationFn = DWORD(WINAPI*)(
    DWORD flags, HANDLE recipient, PHANDLE registration_handle);
using PowerUnregisterSuspendResumeNotificationFn =
    DWORD(WINAPI*)(PVOID registration_handle);

ULONGLONG QueryAwakeMilliseconds() {
  ULONGLONG unbiased_100ns = 0;
  if (QueryUnbiasedInterruptTime(&unbiased_100ns)) {
    return unbiased_100ns / 10000;
  }
  return GetTickCount64();
}

bool IsRunningOnBatteryPower() {
  SYSTEM_POWER_STATUS sps{};
  if (!GetSystemPowerStatus(&sps)) {
    return false;
  }
  // ACLineStatus == 0 means explicitly offline (running on DC battery).
  return sps.ACLineStatus == 0;
}

constexpr POWER_REQUEST_TYPE kExecutionRequiredType =
    static_cast<POWER_REQUEST_TYPE>(3);  // PowerRequestExecutionRequired

}  // namespace

struct WinHostPowerGuard::Impl {
  std::mutex request_mutex;
  HANDLE request = INVALID_HANDLE_VALUE;
  bool system_held = false;
  bool execution_held = false;
  bool away_mode_held = false;
  bool display_held = false;
  bool last_want_display = false;

  std::mutex callback_mutex;
  std::function<void(bool sleeping)> on_power_change;

  HMODULE powrprof_module = nullptr;
  PowerUnregisterSuspendResumeNotificationFn unregister_fn = nullptr;
  HANDLE power_notify_handle = nullptr;

  std::atomic<bool> sleeping{false};
  std::atomic<bool> wake_pending{false};
  std::atomic<bool> rearm_needed{false};
  std::atomic<bool> stopped{false};

  ULONGLONG last_refresh_tick = 0;
  ULONGLONG last_wall_tick = 0;
  ULONGLONG last_awake_ms = 0;

  void ReleaseRequestLocked() {
    if (request == INVALID_HANDLE_VALUE) {
      return;
    }
    if (display_held) {
      PowerClearRequest(request, PowerRequestDisplayRequired);
      display_held = false;
    }
    if (away_mode_held) {
      PowerClearRequest(request, PowerRequestAwayModeRequired);
      away_mode_held = false;
    }
    if (execution_held) {
      PowerClearRequest(request, kExecutionRequiredType);
      execution_held = false;
    }
    if (system_held) {
      PowerClearRequest(request, PowerRequestSystemRequired);
      system_held = false;
    }
    CloseHandle(request);
    request = INVALID_HANDLE_VALUE;
  }

  void AcquireOrUpdateRequestLocked(bool want_display, bool force_recreate) {
    if (force_recreate) {
      ReleaseRequestLocked();
    }
    if (request == INVALID_HANDLE_VALUE) {
      wchar_t reason_text[] =
          L"Keep YunDesk host online while waiting for remote connections";
      REASON_CONTEXT reason{};
      reason.Version = POWER_REQUEST_CONTEXT_VERSION;
      reason.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
      reason.Reason.SimpleReasonString = reason_text;
      request = PowerCreateRequest(&reason);
      if (request == INVALID_HANDLE_VALUE) {
        LOG_WARN("WinHostPowerGuard: PowerCreateRequest failed, error={}",
                 GetLastError());
        return;
      }
      system_held = PowerSetRequest(request, PowerRequestSystemRequired) != 0;
      if (!system_held) {
        LOG_WARN("WinHostPowerGuard: PowerRequestSystemRequired failed, error={}",
                 GetLastError());
      }
      execution_held = PowerSetRequest(request, kExecutionRequiredType) != 0;
      if (!execution_held) {
        LOG_WARN(
            "WinHostPowerGuard: PowerRequestExecutionRequired failed, error={}",
            GetLastError());
      }
      away_mode_held =
          PowerSetRequest(request, PowerRequestAwayModeRequired) != 0;
    }

    if (want_display && !display_held) {
      display_held = PowerSetRequest(request, PowerRequestDisplayRequired) != 0;
    } else if (!want_display && display_held) {
      PowerClearRequest(request, PowerRequestDisplayRequired);
      display_held = false;
    }
    last_want_display = want_display;
  }

  static void ApplyThreadExecutionFlags(bool want_display) {
    EXECUTION_STATE flags =
        ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_AWAYMODE_REQUIRED;
    if (want_display) {
      flags |= ES_DISPLAY_REQUIRED;
    }
    if (!SetThreadExecutionState(flags)) {
      // Some configurations reject ES_AWAYMODE_REQUIRED; fall back cleanly.
      EXECUTION_STATE fallback = ES_CONTINUOUS | ES_SYSTEM_REQUIRED;
      if (want_display) {
        fallback |= ES_DISPLAY_REQUIRED;
      }
      SetThreadExecutionState(fallback);
    }
  }

  void NotifyCallback(bool is_sleeping) {
    std::function<void(bool)> cb;
    {
      std::lock_guard<std::mutex> lock(callback_mutex);
      cb = on_power_change;
    }
    if (cb) {
      cb(is_sleeping);
    }
  }

  static ULONG CALLBACK OnPowerNotification(PVOID context, ULONG type,
                                            PVOID /*setting*/) {
    auto* self = static_cast<Impl*>(context);
    if (!self || self->stopped.load(std::memory_order_acquire)) {
      return ERROR_SUCCESS;
    }
    if (type == PBT_APMSUSPEND) {
      self->sleeping.store(true, std::memory_order_release);
      self->NotifyCallback(true);
    } else if (type == PBT_APMRESUMEAUTOMATIC || type == PBT_APMRESUMESUSPEND) {
      self->sleeping.store(false, std::memory_order_release);
      self->rearm_needed.store(true, std::memory_order_release);
      self->wake_pending.store(true, std::memory_order_release);
      {
        // Immediately recreate kernel-revoked power requests on millisecond 0
        // of automatic resume so Windows's 2-minute unattended post-wake sleep
        // timer (UNATTENDSLEEP) cannot put the PC right back to sleep.
        std::lock_guard<std::mutex> lock(self->request_mutex);
        if (!self->stopped.load(std::memory_order_acquire)) {
          self->AcquireOrUpdateRequestLocked(self->last_want_display, true);
        }
      }
      self->NotifyCallback(false);
    }
    return ERROR_SUCCESS;
  }

  void Start() {
    stopped.store(false, std::memory_order_release);
    last_wall_tick = GetTickCount64();
    last_awake_ms = QueryAwakeMilliseconds();
    last_refresh_tick = last_wall_tick;

    {
      std::lock_guard<std::mutex> lock(request_mutex);
      AcquireOrUpdateRequestLocked(false, false);
    }
    ApplyThreadExecutionFlags(false);

    powrprof_module = LoadLibraryExW(L"powrprof.dll", nullptr,
                                     LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (powrprof_module) {
      auto register_fn =
          reinterpret_cast<PowerRegisterSuspendResumeNotificationFn>(
              GetProcAddress(powrprof_module,
                             "PowerRegisterSuspendResumeNotification"));
      unregister_fn =
          reinterpret_cast<PowerUnregisterSuspendResumeNotificationFn>(
              GetProcAddress(powrprof_module,
                             "PowerUnregisterSuspendResumeNotification"));
      if (register_fn && unregister_fn) {
        WinDeviceNotifySubscribeParameters params{};
        params.callback = &Impl::OnPowerNotification;
        params.context = this;
        const DWORD rc = register_fn(
            kDeviceNotifyCallback, reinterpret_cast<HANDLE>(&params),
            &power_notify_handle);
        if (rc != ERROR_SUCCESS) {
          power_notify_handle = nullptr;
          LOG_WARN(
              "WinHostPowerGuard: PowerRegisterSuspendResumeNotification "
              "failed, rc={}",
              rc);
        }
      }
    }
  }

  void Refresh(bool ui_window_visible) {
    if (stopped.load(std::memory_order_acquire)) {
      return;
    }
    const ULONGLONG wall_now = GetTickCount64();
    const ULONGLONG awake_now = QueryAwakeMilliseconds();
    const ULONGLONG wall_delta =
        wall_now >= last_wall_tick ? (wall_now - last_wall_tick) : 0;
    const ULONGLONG awake_delta =
        awake_now >= last_awake_ms ? (awake_now - last_awake_ms) : 0;
    last_wall_tick = wall_now;
    last_awake_ms = awake_now;

    bool force_rearm = rearm_needed.exchange(false, std::memory_order_acq_rel);
    if (wall_delta > awake_delta + kClockSuspendGapThresholdMs) {
      // Fallback wake detection if system suspended without delivering a
      // notification before this tick.
      sleeping.store(false, std::memory_order_release);
      wake_pending.store(true, std::memory_order_release);
      force_rearm = true;
    }

    const bool want_display = ui_window_visible && IsRunningOnBatteryPower();
    const bool interval_due =
        (wall_now - last_refresh_tick) >= kRefreshIntervalMs;
    if (!force_rearm && !interval_due && want_display == last_want_display) {
      return;
    }

    last_refresh_tick = wall_now;
    {
      std::lock_guard<std::mutex> lock(request_mutex);
      if (!stopped.load(std::memory_order_acquire)) {
        AcquireOrUpdateRequestLocked(want_display, force_rearm);
      }
    }
    ApplyThreadExecutionFlags(want_display);
  }

  void Stop() {
    if (stopped.exchange(true, std::memory_order_acq_rel)) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(callback_mutex);
      on_power_change = nullptr;
    }
    if (power_notify_handle && unregister_fn) {
      unregister_fn(power_notify_handle);
      power_notify_handle = nullptr;
    }
    if (powrprof_module) {
      FreeLibrary(powrprof_module);
      powrprof_module = nullptr;
      unregister_fn = nullptr;
    }
    {
      std::lock_guard<std::mutex> lock(request_mutex);
      ReleaseRequestLocked();
    }
    SetThreadExecutionState(ES_CONTINUOUS);
  }

  ~Impl() { Stop(); }
};

WinHostPowerGuard::WinHostPowerGuard() : impl_(std::make_unique<Impl>()) {
  impl_->Start();
}

WinHostPowerGuard::~WinHostPowerGuard() = default;

void WinHostPowerGuard::SetPowerChangeCallback(
    std::function<void(bool sleeping)> callback) {
  if (!impl_) return;
  std::lock_guard<std::mutex> lock(impl_->callback_mutex);
  impl_->on_power_change = std::move(callback);
}

void WinHostPowerGuard::Refresh(bool ui_window_visible) {
  if (impl_) {
    impl_->Refresh(ui_window_visible);
  }
}

void WinHostPowerGuard::Stop() {
  if (impl_) {
    impl_->Stop();
  }
}

bool WinHostPowerGuard::TakeWakeEvent() {
  return impl_ &&
         impl_->wake_pending.exchange(false, std::memory_order_acq_rel);
}

bool WinHostPowerGuard::IsSleeping() const {
  return impl_ && impl_->sleeping.load(std::memory_order_acquire);
}

}  // namespace crossdesk
