#pragma once
#include <windows.h>

namespace weasel {
// Keeps a transparent WH_KEYBOARD_LL entry newest in the chain while the TSF
// hook is armed. Windows silently stops delivering low-level keyboard hooks
// to a foreground process that also registered raw keyboard input; a newer
// hook owned by a process without such a registration restores the chain.
// The callback only forwards: it must never block, log, or read the key.
class NovaHookRelay {
 public:
  NovaHookRelay() = default;
  ~NovaHookRelay() { Stop(); }
  NovaHookRelay(const NovaHookRelay&) = delete;
  NovaHookRelay& operator=(const NovaHookRelay&) = delete;

  void Start();
  void Stop();
  // Re-enter the chain after the TSF hook, making this relay the newest hook.
  void Update();
  void Disable();

 private:
  static DWORD WINAPI ThreadProc(LPVOID);
  void Post(UINT message) const;

  HANDLE thread_ = nullptr;
  DWORD thread_id_ = 0;
};
}  // namespace weasel
