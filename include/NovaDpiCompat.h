#pragma once

#include <ShellScalingApi.h>
#include <windows.h>

namespace nova_win {

inline HMODULE ShcoreModule() {
  static HMODULE mod = []() -> HMODULE {
    HMODULE h = ::GetModuleHandleW(L"shcore.dll");
    if (!h)
      h = ::LoadLibraryW(L"shcore.dll");
    return h;
  }();
  return mod;
}

inline HRESULT SetProcessDpiAwarenessCompat(PROCESS_DPI_AWARENESS value) {
  using Fn = HRESULT(WINAPI*)(PROCESS_DPI_AWARENESS);
  static Fn fn = []() -> Fn {
    HMODULE h = ShcoreModule();
    return h ? reinterpret_cast<Fn>(
                   ::GetProcAddress(h, "SetProcessDpiAwareness"))
             : nullptr;
  }();
  return fn ? fn(value) : E_NOTIMPL;
}

inline HRESULT GetDpiForMonitorCompat(HMONITOR monitor,
                                      MONITOR_DPI_TYPE dpiType,
                                      UINT* dpiX,
                                      UINT* dpiY) {
  using Fn = HRESULT(WINAPI*)(HMONITOR, MONITOR_DPI_TYPE, UINT*, UINT*);
  static Fn fn = []() -> Fn {
    HMODULE h = ShcoreModule();
    return h ? reinterpret_cast<Fn>(::GetProcAddress(h, "GetDpiForMonitor"))
             : nullptr;
  }();
  if (fn)
    return fn(monitor, dpiType, dpiX, dpiY);
  if (dpiX)
    *dpiX = 96;
  if (dpiY)
    *dpiY = 96;
  return E_NOTIMPL;
}

}  // namespace nova_win
