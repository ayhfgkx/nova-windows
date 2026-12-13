// 高权限按键接管助手（最小实现）。
//
// 存在的唯一理由：管理员级 AHK 之类的低层钩子会在普通进程之前看到按键，普通权限的
// TSF 钩子拿不到已被它们吞掉的组合键。这个进程以管理员身份装自己的 WH_KEYBOARD_LL，
// 和它们同级竞争，从而抢到「修饰键+字母」。
//
// 设计取舍（为了最小化代码）：
//   * 状态走 HKCU 的 DWORD（见 include/NovaElevatedHook.h），不用命名管道与鉴权；
//   * 只吞「命中的那个字母」，不吞修饰键边沿 —— 因此不需要补注入记账：对方能看到
//     Alt 按下，但永远等不到 W，它的 !w 热键自然不成立；
//   * 跳转复用 TSF 已有的 kJumpMessage，不需要新协议。
#include <windows.h>

#include <atomic>
#include <cwchar>

#include "NovaElevatedHook.h"
#include "NovaKeyHook.h"

namespace {

std::atomic<nova::elevated::State> g_state;
std::atomic<unsigned> g_held{0};
std::atomic<unsigned> g_physical{0};
std::atomic<DWORD> g_main_thread{0};
HHOOK g_hook = nullptr;

bool SwallowLetter(unsigned vk, unsigned physical, bool repeat,
                   const nova::elevated::State& state) {
  if (state.armed == 0 || state.window == 0 || state.modifier == 0)
    return false;
  if (physical != state.modifier)
    return false;
  if (vk < 'A' || vk > 'Z')
    return false;
  const unsigned bit = 1u << (vk - 'A');
  if (state.scope == 0 && (state.mask & bit) == 0)
    return false;
  (void)repeat;
  return true;
}

unsigned PhysicalModifiers() {
  return g_physical.load(std::memory_order_relaxed);
}

// 修饰键边沿自己记：LL 回调里 GetAsyncKeyState 反映的是"上一个状态"，
// 用它判断当前组合键会随机失败。
void TrackModifier(unsigned vk, bool up) {
  unsigned group = 0;
  switch (vk) {
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
      group = 4;
      break;
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
      group = 8;
      break;
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
      group = 1;
      break;
    case VK_LWIN:
    case VK_RWIN:
      group = 2;
      break;
    default:
      return;
  }
  unsigned physical = g_physical.load(std::memory_order_relaxed);
  if (up)
    physical &= ~group;
  else
    physical |= group;
  g_physical.store(physical, std::memory_order_relaxed);
}

LRESULT CALLBACK HookProc(int code, WPARAM wParam, LPARAM lParam) {
  if (code < 0)
    return CallNextHookEx(nullptr, code, wParam, lParam);
  const int message = static_cast<int>(wParam);
  if (message != WM_KEYDOWN && message != WM_SYSKEYDOWN &&
      message != WM_KEYUP && message != WM_SYSKEYUP)
    return CallNextHookEx(nullptr, code, wParam, lParam);
  const auto* key = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
  if ((key->flags & LLKHF_INJECTED) != 0)
    return CallNextHookEx(nullptr, code, wParam, lParam);

  const unsigned vk = key->vkCode;
  const bool up = (key->flags & LLKHF_UP) != 0;
  TrackModifier(vk, up);
  if (vk < 'A' || vk > 'Z')
    return CallNextHookEx(nullptr, code, wParam, lParam);
  const unsigned bit = 1u << (vk - 'A');
  const nova::elevated::State state = g_state.load();

  if (up) {
    if ((g_held.load() & bit) == 0)
      return CallNextHookEx(nullptr, code, wParam, lParam);
    g_held.fetch_and(~bit);
    return 1;
  }
  const bool repeat = (g_held.load() & bit) != 0;
  if (!SwallowLetter(vk, PhysicalModifiers(), repeat, state))
    return CallNextHookEx(nullptr, code, wParam, lParam);
  // 目标窗口必须属于当前前台进程：切换应用后旧窗口句柄还没刷新时，
  // 吞掉按键只会让消息投给已经失焦的应用，等于把键丢了。
  const HWND target = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(state.window));
  const HWND foreground = GetForegroundWindow();
  DWORD target_pid = 0, foreground_pid = 0;
  GetWindowThreadProcessId(target, &target_pid);
  GetWindowThreadProcessId(foreground, &foreground_pid);
  if (target_pid == 0 || foreground_pid == 0 || target_pid != foreground_pid)
    return CallNextHookEx(nullptr, code, wParam, lParam);
  // 投递失败就不要吞：宁可让应用拿到这个键，也不能让按键凭空消失。
  if (PostMessageW(target, nova::keyhook::kJumpMessage,
                   static_cast<WPARAM>(vk - 'A'), 0) == 0)
    return CallNextHookEx(nullptr, code, wParam, lParam);
  g_held.fetch_or(bit);
  return 1;
}

DWORD WINAPI PollProc(void*) {
  for (;;) {
    if (nova::elevated::ReadStop()) {
      // 只让轮询线程返回不会结束进程：主线程还在 GetMessage 里等消息。
      const DWORD main_thread = g_main_thread.load();
      if (main_thread != 0)
        PostThreadMessageW(main_thread, WM_QUIT, 0, 0);
      return 0;
    }
    g_state.store(nova::elevated::ReadState());
    Sleep(40);
  }
}

int SelfTest() {
  nova::elevated::State state;
  state.armed = 1;
  state.modifier = 8;
  state.scope = 1;
  state.window = 1;
  const bool ok = SwallowLetter('W', 8, false, state) &&
                  !SwallowLetter('W', 0, false, state) &&
                  !SwallowLetter('W', 4, false, state);
  state.scope = 0;
  state.mask = 1u << ('K' - 'A');
  const bool scoped = SwallowLetter('K', 8, false, state) &&
                      !SwallowLetter('W', 8, false, state);
  state.armed = 0;
  const bool disarmed = !SwallowLetter('K', 8, false, state);
  return ok && scoped && disarmed ? 0 : 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  if (wcsstr(GetCommandLineW(), L"--self-test") != nullptr)
    return SelfTest();
  // 同一会话只允许一个助手：重复启动直接退出，避免两条管理员钩子。
  HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\NovaElevatedHookHost");
  if (mutex == nullptr || GetLastError() == ERROR_ALREADY_EXISTS)
    return 0;
  g_main_thread.store(GetCurrentThreadId());
  nova::elevated::State initial;
  initial.armed = 0;
  g_state.store(initial);
  HANDLE poll = CreateThread(nullptr, 0, PollProc, nullptr, 0, nullptr);
  if (poll != nullptr)
    CloseHandle(poll);
  g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
  if (g_hook == nullptr)
    return 1;
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  UnhookWindowsHookEx(g_hook);
  return 0;
}
