#ifndef NOVA_HOOK_RELAY_STANDALONE
#include "stdafx.h"
#endif
#include "NovaHookRelay.h"

namespace weasel {
namespace {

constexpr UINT kRelayUpdate = WM_APP + 0x70;
constexpr UINT kRelayDisable = WM_APP + 0x71;
constexpr UINT kRelayQuit = WM_APP + 0x72;

HHOOK g_relay_hook = nullptr;
HANDLE g_relay_ready = nullptr;

// The callback must stay cheap: Windows unhooks a low-level hook whose thread
// cannot return it quickly. It only forwards the chain.
LRESULT CALLBACK RelayProc(int code, WPARAM wParam, LPARAM lParam) {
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
  ::SetEvent(g_relay_ready);
  for (;;) {
    const BOOL result = ::GetMessageW(&message, nullptr, 0, 0);
    if (result <= 0)
      break;
    if (message.message == kRelayQuit)
      break;
    if (message.message == kRelayUpdate) {
      RemoveRelayHook();
      InstallRelayHook();
    } else if (message.message == kRelayDisable) {
      RemoveRelayHook();
    }
  }
  RemoveRelayHook();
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
