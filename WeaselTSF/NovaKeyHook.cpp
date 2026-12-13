#include "stdafx.h"

#include <NovaKeyHook.h>
#include <NovaLetterJumpTrace.h>

// 最高优先级模式的低层键盘钩子(最终形态)。
//
// 目标:把「修饰键 + 字母」整条组合键在别的全局热键之前抢过来,应用和其它全局
// 钩子都收不到。
//
// 三个要点(缺一个就会被 AutoHotkey 之类的程序抢走):
//   1. 钩子装在专用线程上,并且由这个线程抽消息 —— 低层钩子的回调在安装它的线程
//      上执行,不抽消息就等于装了个不会回调的钩子。
//   2. 修饰键边沿也由钩子吞掉 —— 对方(AHK)在条件热键的条件变化时会重装自己的
//      键盘钩子从而排到链首;我们吞掉修饰键,对方就看不到这个修饰键,条件不会变,
//      也就不会重装,我们就永久保持链首。
//   3. 每次修饰键按下时同步重装(Unhook + SetWindowsHookEx) ——
//   低层钩子按安装顺序
//      的逆序调用,重装一次才能抢回链首;对同一个 hook proc 重复 SetWindowsHookEx
//      不会改变链位置,所以必须先卸再装。
#include <cstdio>

namespace nova {
namespace keyhook {
namespace {

constexpr DWORD kMsgInstall = WM_APP + 0x61;
constexpr DWORD kMsgRearm = WM_APP + 0x62;
constexpr DWORD kMsgUninstall = WM_APP + 0x63;
constexpr DWORD kMsgQuit = WM_APP + 0x64;

Snapshot g_state;

// 钩子线程私有状态。
HHOOK g_hook = nullptr;
std::atomic<unsigned> g_seen{0};
std::atomic<unsigned> g_swallowed{0};
DWORD g_thread_id = 0;
HANDLE g_thread = nullptr;
HANDLE g_ready = nullptr;
std::atomic<HWND> g_jump_window{nullptr};

// 钩子自己维护的修饰键状态:异步键状态(GetAsyncKeyState)在钩子回调**之后**才
// 更新,刚按下的修饰键在那里还看不出来。
std::atomic<unsigned> g_physical{0};
// 被我们吞掉的修饰键边沿(抬起也要吞),以及它的 vk/extended,供 TSF 层补注入用。
std::atomic<unsigned> g_owned_edges{0};
std::atomic<unsigned> g_owned_edge_vk{0};
std::atomic<unsigned> g_owned_edge_extended{0};
// 被吞下(因此必须连抬起一起吞)的字母。
std::atomic<unsigned> g_held_letters{0};

unsigned GroupOfVk(unsigned vk) {
  switch (vk) {
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
      return kCtrl;
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
      return kAlt;
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
      return kShift;
    case VK_LWIN:
    case VK_RWIN:
      return kWin;
    default:
      return kNone;
  }
}

bool IsRightAlt(unsigned vk, bool extended) {
  return vk == VK_RMENU || (vk == VK_MENU && extended);
}

void TrackModifier(unsigned vk, bool extended, bool keyUp) {
  const unsigned group = GroupOfVk(vk);
  if (group == kNone)
    return;
  unsigned physical = g_physical.load(std::memory_order_relaxed);
  if (keyUp) {
    physical &= ~group;
    // AltGr 只在右 Alt 与 Ctrl 同时按住时成立。任一抬起都要重算，否则组字
    // 期间按过一次 AltGr 后还带上这一位，后续组合键会被永久判为不匹配。
    if ((physical & kAltGr) != 0 &&
        ((physical & kCtrl) == 0 ||
         (GetAsyncKeyState(VK_RMENU) & 0x8000) == 0))
      physical &= ~kAltGr;
  } else {
    physical |= group;
    if (group == kAlt && IsRightAlt(vk, extended) && (physical & kCtrl) != 0)
      physical |= kAltGr;
  }
  g_physical.store(physical, std::memory_order_relaxed);
}

std::atomic<bool> g_enabled{false};

bool PriorityEnabled() {
  return g_enabled.load(std::memory_order_relaxed) &&
         g_state.armed.load(std::memory_order_relaxed);
}

unsigned SeedPhysicalFromSystem() {
  unsigned physical = 0;
  if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0)
    physical |= kCtrl;
  if ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0)
    physical |= kAlt;
  if ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0)
    physical |= kShift;
  if ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 ||
      (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0)
    physical |= kWin;
  return physical;
}


// 独立于 trace 的探针：trace 关闭或字段被过滤时，仍能确认"线程活了没有、
// 回调有没有进来"。只写几个关键节点，正常使用几乎无开销。
void Probe(const char* tag) {
  wchar_t path[MAX_PATH] = {};
  if (GetTempPathW(MAX_PATH, path) == 0)
    return;
  wcscat_s(path, L"nova_hook_probe.log");
  HANDLE file = CreateFileW(path, FILE_APPEND_DATA,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE)
    return;
  char line[160] = {};
  const int count = sprintf_s(line, "%s pid=%lu thread=%lu ts=%llu\r\n", tag,
                              GetCurrentProcessId(), GetCurrentThreadId(),
                              static_cast<unsigned long long>(GetTickCount64()));
  DWORD written = 0;
  if (count > 0)
    WriteFile(file, line, static_cast<DWORD>(count), &written, nullptr);
  CloseHandle(file);
}
LRESULT CALLBACK HookProc(int code, WPARAM wParam, LPARAM lParam) {
  if (code < 0)
    return CallNextHookEx(nullptr, code, wParam, lParam);
  const int message = static_cast<int>(wParam);
  if (message != WM_KEYDOWN && message != WM_SYSKEYDOWN &&
      message != WM_KEYUP && message != WM_SYSKEYUP)
    return CallNextHookEx(nullptr, code, wParam, lParam);

  const auto* key = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
  if (key->flags & LLKHF_INJECTED)
    return CallNextHookEx(nullptr, code, wParam, lParam);
  Event event;
  event.vk = key->vkCode;
  event.extended = (key->flags & LLKHF_EXTENDED) != 0;
  event.keyUp = (key->flags & LLKHF_UP) != 0;
  event.repeat = event.vk >= 'A' && event.vk <= 'Z' &&
                 (g_held_letters.load(std::memory_order_relaxed) &
                  (1u << (event.vk - 'A'))) != 0;
  TrackModifier(event.vk, event.extended, event.keyUp);
  event.physical = g_physical.load(std::memory_order_relaxed);

  const unsigned held = g_held_letters.load(std::memory_order_relaxed);
  const Decision decision = Decide(event, g_state, held);
  // 回调里绝对不能做文件 I/O：低层钩子超过 LowLevelHooksTimeout（默认 300ms）
  // 会被系统静默摘掉，之后再也收不到按键。这里只累加计数，由线程循环择机落盘。
  g_seen.fetch_add(1, std::memory_order_relaxed);
  if (decision.swallow)
    g_swallowed.fetch_add(1, std::memory_order_relaxed);
  if (!decision.swallow)
    return CallNextHookEx(nullptr, code, wParam, lParam);

  if (decision.edge) {
    // 修饰键边沿:吞掉它。对方看不到这个修饰键,就不会因为条件变化重装钩子,
    // 我们就保持链首。抬起也要吞,否则应用会收到一个孤立的抬起。
    if (!decision.release) {
      g_owned_edges.fetch_or(decision.modifier, std::memory_order_relaxed);
      g_owned_edge_vk.store(event.vk, std::memory_order_relaxed);
      g_owned_edge_extended.store(event.extended ? 1u : 0u,
                                  std::memory_order_relaxed);
    } else {
      g_owned_edges.fetch_and(~decision.modifier, std::memory_order_relaxed);
    }
    return 1;
  }

  if (decision.letter) {
    const unsigned bit = 1u << static_cast<unsigned>(decision.index);
    if (decision.release)
      g_held_letters.fetch_and(~bit, std::memory_order_relaxed);
    else
      g_held_letters.fetch_or(bit, std::memory_order_relaxed);
    if (decision.chord) {
      // 跳转要在 UI 线程做(TSF 的上下文只能在 UI 线程操作)。
      const HWND window = g_jump_window.load(std::memory_order_relaxed);
      if (window != nullptr)
        PostMessageW(window, kJumpMessage, static_cast<WPARAM>(decision.index),
                     0);
    }
  }
  return 1;  // 吞掉:应用与其它全局钩子都收不到
}

// ---------------------------------------------------------------------------
// 钩子线程
// ---------------------------------------------------------------------------

void InstallOnHookThread() {
  if (!PriorityEnabled())
    return;
  if (g_hook != nullptr)
    return;
  HMODULE module = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                          reinterpret_cast<LPCWSTR>(&HookProc), &module)) {
    nova::trace::Composition("hook_module_fail",
                             static_cast<unsigned>(GetLastError()), 0);
    return;
  }
  HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, module, 0);
  if (hook == nullptr) {
    // 装不上时必须能在 trace 里看见:否则只能靠"按键没被吞"反推。
    nova::trace::Composition("hook_install_fail",
                             static_cast<unsigned>(GetLastError()), 0);
    return;
  }
  g_hook = hook;
  Probe("hook_install_ok");
  nova::trace::Composition("hook_install_ok", 0, 0);
}

// 先卸再装:低层钩子按安装顺序的逆序调用,重装一次才能抢回链首;对同一个
// hook proc 重复 SetWindowsHookEx 不会改变链位置。
void RearmOnHookThread() {
  if (!PriorityEnabled())
    return;
  if (g_hook != nullptr) {
    UnhookWindowsHookEx(g_hook);
    g_hook = nullptr;
  }
  g_held_letters.store(0, std::memory_order_relaxed);
  InstallOnHookThread();
}

void UninstallOnHookThread() {
  if (g_hook != nullptr) {
    UnhookWindowsHookEx(g_hook);
    g_hook = nullptr;
  }
  g_held_letters.store(0, std::memory_order_relaxed);
  g_physical.store(SeedPhysicalFromSystem(), std::memory_order_relaxed);
  g_owned_edges.store(0, std::memory_order_relaxed);
}

DWORD WINAPI HookThreadProc(LPVOID) {
  // 建立消息队列后才能 PostThreadMessage。
  MSG msg;
  PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
  g_thread_id = GetCurrentThreadId();
  Probe("hook_thread_start");
  if (g_ready != nullptr)
    SetEvent(g_ready);
  for (;;) {
    // 带超时地等消息：超时这一拍用来把回调里累加的计数落盘（文件 I/O 不能出现在
    // 回调内，否则会超过 LowLevelHooksTimeout 被系统摘钩）。
    const DWORD wait =
        MsgWaitForMultipleObjectsEx(0, nullptr, 500, QS_ALLINPUT, 0);
    if (wait != WAIT_OBJECT_0) {
      const unsigned seen = g_seen.exchange(0, std::memory_order_relaxed);
      const unsigned swallowed =
          g_swallowed.exchange(0, std::memory_order_relaxed);
      if (seen != 0)
        nova::trace::Composition("hook_stats", seen, swallowed);
      continue;
    }
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
        UninstallOnHookThread();
        return 0;
      }
      switch (msg.message) {
        case kMsgInstall:
          InstallOnHookThread();
          break;
        case kMsgRearm:
          RearmOnHookThread();
          break;
        case kMsgUninstall:
          UninstallOnHookThread();
          break;
        case kMsgQuit:
          UninstallOnHookThread();
          return 0;
        default:
          TranslateMessage(&msg);
          DispatchMessageW(&msg);
          break;
      }
    }
  }
}

void PostToHookThread(DWORD message) {
  if (g_thread_id != 0)
    PostThreadMessage(g_thread_id, message, 0, 0);
}

// 定时重装:一个独立线程按周期给钩子线程发消息(不依赖窗口定时器)。

}  // namespace

// ---------------------------------------------------------------------------
// 纯判定
// ---------------------------------------------------------------------------

Decision Decide(const Event& event, const Snapshot& state, unsigned heldMask) {
  Decision decision;
  if (!state.armed.load(std::memory_order_relaxed))
    return decision;

  const unsigned configured = state.configured.load(std::memory_order_relaxed);
  if (configured == 0)
    return decision;

  const unsigned group = GroupOfVk(event.vk);
  if (group != 0) {
    // 修饰键边沿:吞掉「配置里的那个修饰键」的按下与抬起。
    //   * 吞掉按下 → 对方(AHK)看不到这个修饰键,条件热键的条件不会变,也就不会
    //     重装自己的钩子 → 我们保持链首;
    //   * 吞掉抬起 → 应用不会收到孤立的抬起。
    // 别的修饰键(Shift/Win/AltGr 等)一律放行。
    if ((configured & group) == 0)
      return decision;
    const unsigned owned = OwnedEdgeMask().load(std::memory_order_relaxed);
    if (event.keyUp) {
      if ((owned & group) == 0)
        return decision;  // 不是我们吞的那一次抬起 → 放行
      decision.swallow = true;
      decision.edge = true;
      decision.release = true;
      decision.modifier = group;
      return decision;
    }
    if (event.physical != configured)
      return decision;  // Extra Shift/Win/AltGr belongs to the application.
    decision.swallow = true;
    decision.edge = true;
    decision.release = false;
    decision.modifier = group;
    return decision;
  }

  if (event.vk >= 'A' && event.vk <= 'Z') {
    const unsigned index = event.vk - 'A';
    const unsigned bit = 1u << index;
    if (event.keyUp) {
      // 只有按下被吞过,抬起才一起吞,避免应用收到孤立的抬起。
      if ((heldMask & bit) == 0)
        return decision;
      decision.swallow = true;
      decision.letter = true;
      decision.release = true;
      decision.index = static_cast<int>(index);
      return decision;
    }
    if (event.physical != configured)
      return decision;  // 修饰键必须精确等于配置值
    const unsigned scope = state.scope.load(std::memory_order_relaxed);
    const bool inCandidateSet =
        (state.candidateMask.load(std::memory_order_relaxed) & bit) != 0;
    if (scope == 0 && !inCandidateSet)
      return decision;  // scope=0 只接管候选集合内的字母
    decision.swallow = true;
    decision.letter = true;
    decision.index = static_cast<int>(index);
    decision.modifier = configured;
    // The plugin receives every captured chord, including scope-all misses.
    decision.chord = true;
    return decision;
  }

  return decision;
}

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------

std::atomic<unsigned>& OwnedEdgeMask() {
  return g_owned_edges;
}

unsigned OwnedEdgeVk() {
  return g_owned_edge_vk.load(std::memory_order_relaxed);
}

bool OwnedEdgeExtended() {
  return g_owned_edge_extended.load(std::memory_order_relaxed) != 0;
}

bool Start() {
  if (g_thread != nullptr)
    return true;
  g_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (g_ready == nullptr)
    return false;
  g_thread = CreateThread(nullptr, 0, HookThreadProc, nullptr, 0, nullptr);
  if (g_thread == nullptr) {
    CloseHandle(g_ready);
    g_ready = nullptr;
    return false;
  }
  WaitForSingleObject(g_ready, 5000);
  return true;
}

void Stop() {
  if (g_thread == nullptr)
    return;
  Probe("hook_thread_stop");
  PostToHookThread(kMsgQuit);
  WaitForSingleObject(g_thread, 5000);
  CloseHandle(g_thread);
  g_thread = nullptr;
  if (g_ready != nullptr) {
    CloseHandle(g_ready);
    g_ready = nullptr;
  }
  g_thread_id = 0;
}

void UpdateArmed(bool armed,
                 unsigned configuredModifier,
                 unsigned scope,
                 unsigned candidateMask,
                 bool enabled) {
  g_enabled.store(enabled, std::memory_order_relaxed);
  armed = armed && enabled;
  g_state.configured.store(configuredModifier, std::memory_order_relaxed);
  g_state.scope.store(scope, std::memory_order_relaxed);
  g_state.candidateMask.store(candidateMask, std::memory_order_relaxed);
  g_state.armed.store(armed, std::memory_order_relaxed);
  if (armed) {
    if (g_thread == nullptr)
      Start();
    PostToHookThread(kMsgInstall);
  } else {
    PostToHookThread(kMsgUninstall);
  }
}

void OnModifierPressed(unsigned modifierGroup) {
  if (!PriorityEnabled())
    return;
  if (g_thread == nullptr && !Start())
    return;
  // 刚按下的修饰键在异步键状态里还看不出来(钩子回调先于状态更新),这里补上。
  if (modifierGroup != kNone)
    g_physical.fetch_or(modifierGroup, std::memory_order_relaxed);
  else
    g_physical.store(SeedPhysicalFromSystem(), std::memory_order_relaxed);
  PostToHookThread(kMsgRearm);
}

void SetJumpWindow(HWND hwnd) {
  g_jump_window.store(hwnd, std::memory_order_relaxed);
}

}  // namespace keyhook
}  // namespace nova
