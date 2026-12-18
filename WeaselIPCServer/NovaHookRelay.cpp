#include "stdafx.h"
#include "NovaHookRelay.h"
#include <NovaDiagLog.h>
#include <atomic>

namespace weasel {
namespace {

constexpr UINT kRelayUpdate = WM_APP + 0x70;
constexpr UINT kRelayDisable = WM_APP + 0x71;
constexpr UINT kRelayQuit = WM_APP + 0x72;

HHOOK g_relay_hook = nullptr;
HANDLE g_relay_ready = nullptr;
std::atomic<unsigned> g_relay_seen{0};

// The callback must stay cheap: Windows unhooks a low-level hook whose thread
// cannot return it quickly. It only forwards the chain.
LRESULT CALLBACK RelayProc(int code, WPARAM wParam, LPARAM lParam) {
  if (code >= 0)
    g_relay_seen.fetch_add(1, std::memory_order_relaxed);
  return ::CallNextHookEx(nullptr, code, wParam, lParam);
}

bool InstallRelayHook() {
  HMODULE module = nullptr;
  if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
          reinterpret_cast<LPCWSTR>(&RelayProc), &module))
    return false;
  g_relay_hook = ::SetWindowsHookExW(WH_KEYBOARD_LL, RelayProc, module, 0);
  return g_relay_hook != nullptr;
}

void RemoveRelayHook() {
  if (g_relay_hook != nullptr) {
    ::UnhookWindowsHookEx(g_relay_hook);
    g_relay_hook = nullptr;
  }
}

}  // namespace

DWORD WINAPI NovaHookRelay::ThreadProc(LPVOID) {
  MSG message;
  ::PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
  nova_diag::Write(nova_diag::Format("hook relay: thread started tid=%lu",
      static_cast<unsigned long>(::GetCurrentThreadId())));
  ::SetEvent(g_relay_ready);
  for (;;) {
    const BOOL result = ::GetMessageW(&message, nullptr, 0, 0);
    if (result <= 0)
      break;
    if (message.message == kRelayQuit)
      break;
    if (message.message == kRelayUpdate) {
      RemoveRelayHook();
      ::SetLastError(0);
      const bool installed = InstallRelayHook();
      nova_diag::Write(nova_diag::Format(
          "hook relay: update installed=%d hook=0x%p error=%lu tid=%lu seen=%u",
          installed ? 1 : 0, reinterpret_cast<void*>(g_relay_hook),
          static_cast<unsigned long>(::GetLastError()),
          static_cast<unsigned long>(::GetCurrentThreadId()),
          g_relay_seen.load(std::memory_order_relaxed)));
    } else if (message.message == kRelayDisable) {
      RemoveRelayHook();
      nova_diag::Write(nova_diag::Format("hook relay: disabled tid=%lu seen=%u",
          static_cast<unsigned long>(::GetCurrentThreadId()),
          g_relay_seen.load(std::memory_order_relaxed)));
    }
  }
  RemoveRelayHook();
  nova_diag::Write(nova_diag::Format("hook relay: thread exit tid=%lu seen=%u",
      static_cast<unsigned long>(::GetCurrentThreadId()),
      g_relay_seen.load(std::memory_order_relaxed)));
  return 0;
}

void NovaHookRelay::Post(UINT message) const {
  if (thread_id_ != 0)
    ::PostThreadMessageW(thread_id_, message, 0, 0);
}

void NovaHookRelay::Start() {
  if (thread_ != nullptr)
    return;
  g_relay_ready = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (g_relay_ready == nullptr)
    return;
  thread_ = ::CreateThread(nullptr, 0, ThreadProc, this, 0, &thread_id_);
  if (thread_ == nullptr) {
    ::CloseHandle(g_relay_ready);
    g_relay_ready = nullptr;
    thread_id_ = 0;
    return;
  }
  ::WaitForSingleObject(g_relay_ready, 5000);
  ::CloseHandle(g_relay_ready);
  g_relay_ready = nullptr;
}

void NovaHookRelay::Stop() {
  if (thread_ == nullptr)
    return;
  Post(kRelayQuit);
  ::WaitForSingleObject(thread_, 5000);
  ::CloseHandle(thread_);
  thread_ = nullptr;
  thread_id_ = 0;
}

void NovaHookRelay::Update() {
  Post(kRelayUpdate);
}

void NovaHookRelay::Disable() {
  Post(kRelayDisable);
}

}  // namespace weasel
