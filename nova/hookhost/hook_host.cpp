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
  unsigned physical = 0;
  if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0)
    physical |= 4;
  if ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0)
    physical |= 8;
  if ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0)
    physical |= 1;
  if ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 ||
      (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0)
    physical |= 2;
  return physical;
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
  if (vk < 'A' || vk > 'Z')
    return CallNextHookEx(nullptr, code, wParam, lParam);
  const unsigned bit = 1u << (vk - 'A');
  const bool up = (key->flags & LLKHF_UP) != 0;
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
  // 投递失败就不要吞：宁可让应用拿到这个键，也不能让按键凭空消失。
  if (PostMessageW(reinterpret_cast<HWND>(static_cast<ULONG_PTR>(state.window)),
                   nova::keyhook::kJumpMessage, static_cast<WPARAM>(vk - 'A'),
                   0) == 0)
    return CallNextHookEx(nullptr, code, wParam, lParam);
  g_held.fetch_or(bit);
  return 1;
}

DWORD WINAPI PollProc(void*) {
  for (;;) {
    if (nova::elevated::ReadStop())
      return 0;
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
