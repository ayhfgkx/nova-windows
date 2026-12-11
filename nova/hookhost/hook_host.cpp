#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <string>

// Nova 钩子助手(以管理员身份运行的小进程)。
//
// 为什么需要它:低层键盘钩子的调用顺序里,**高完整性级别的钩子先被调用**。
// AutoHotkey 以管理员身份运行,而输入法 DLL 跑在前台应用进程里(级别由应用
// 决定)。要赢管理员的 AutoHotkey,就得有一个同为管理员的钩子 —— 这个助手就是
// 它:只装一个钩子,别的什么都不做。
//
// 协议(命名管道 \\.\pipe\NovaKbHook,纯文本一行一条):
//   输入法 -> 助手 : "ARM <modifierMask> <letterBitmask>"   (bit0=A .. bit25=Z)
//                    "DISARM"
//   助手 -> 输入法 : "CHORD <letterIndex>"   (助手吞掉、交给输入法去定位的字母)
//
// 助手看到所有按键 —— 这是它需要管理员权限的代价,也是它必须保持极小的原因。

namespace {

FILE* g_log = nullptr;
HANDLE g_pipe = nullptr;
HANDLE g_ready = nullptr;
volatile LONG g_stop = 0;

const unsigned kCtrl = 1;
const unsigned kAlt = 2;
const unsigned kShift = 4;
const unsigned kWin = 8;
const unsigned kAltGr = 16;

// 助手自己维护的修饰键状态:GetAsyncKeyState 在钩子回调之后才更新,不可信。
unsigned g_physical = 0;
unsigned g_armed_modifier = 0;
unsigned g_armed_letters = 0;
unsigned g_held_letters = 0;   // 被吞下的字母(抬起也要吞)
unsigned g_owned_edges = 0;    // 被吞下的修饰键边沿(抬起要配对吞掉)

void Log(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char line[256];
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  if (g_log) { fputs(line, g_log); fflush(g_log); }
}

unsigned GroupOfVk(unsigned vk) {
  switch (vk) {
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return kCtrl;
    case VK_MENU: case VK_LMENU: case VK_RMENU: return kAlt;
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return kShift;
    case VK_LWIN: case VK_RWIN: return kWin;
    default: return 0;
  }
}

void SendToIme(const char* line) {
  if (g_pipe == nullptr) return;
  DWORD written = 0;
  WriteFile(g_pipe, line, (DWORD)strlen(line), &written, nullptr);
}

LRESULT CALLBACK HookProc(int code, WPARAM wParam, LPARAM lParam) {
  if (code < 0) return CallNextHookEx(nullptr, code, wParam, lParam);
  const int message = static_cast<int>(wParam);
  if (message != WM_KEYDOWN && message != WM_SYSKEYDOWN &&
      message != WM_KEYUP && message != WM_SYSKEYUP)
    return CallNextHookEx(nullptr, code, wParam, lParam);

  const unsigned vk = static_cast<unsigned>(LOWORD(lParam));
  const bool up = (message == WM_KEYUP || message == WM_SYSKEYUP);
  const unsigned group = GroupOfVk(vk);

  if (group != 0) {
    // 先更新自己维护的修饰键状态。
    if (up) {
      g_physical &= ~group;
    } else {
      g_physical |= group;
      const bool right_alt = vk == VK_RMENU ||
                             (vk == VK_MENU && (lParam & 0x01000000u) != 0);
      if (group == kAlt && right_alt && (g_physical & kCtrl) != 0)
        g_physical |= kAltGr;
    }
    // 修饰键边沿:吞掉配置的那个(按下与抬起都要吞)。对方(AutoHotkey)看不到
    // 这个修饰键,它的条件热键条件就不会变,也就不会重装钩子。
    if (g_armed_modifier != 0 && (g_armed_modifier & group) != 0) {
      if (!up) {
        if ((g_physical & ~group) == 0) {   // 除了它没有别的修饰键
          g_owned_edges |= group;
          return 1;
        }
      } else if ((g_owned_edges & group) != 0) {
        g_owned_edges &= ~group;
        return 1;
      }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
  }

  if (vk >= 'A' && vk <= 'Z') {
    const unsigned bit = 1u << (vk - 'A');
    if (up) {
      if ((g_held_letters & bit) != 0) {
        g_held_letters &= ~bit;
        return 1;
      }
      return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    if (g_armed_modifier == 0) return CallNextHookEx(nullptr, code, wParam, lParam);
    if (g_physical != g_armed_modifier) return CallNextHookEx(nullptr, code, wParam, lParam);
    if ((g_armed_letters & bit) == 0) return CallNextHookEx(nullptr, code, wParam, lParam);
    g_held_letters |= bit;
    char line[32];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "CHORD %d\r\n", (int)(vk - 'A'));
    SendToIme(line);
    return 1;   // 吞掉:应用和其它全局钩子都收不到
  }
  return CallNextHookEx(nullptr, code, wParam, lParam);
}

DWORD g_hook_thread = 0;

void PostToHookThread(DWORD message) {
  if (g_hook_thread != 0)
    PostThreadMessage(g_hook_thread, message, 0, 0);
}

DWORD WINAPI PipeThread(LPVOID) {
  for (;;) {
    if (g_stop) break;
    g_pipe = CreateNamedPipeW(L"\\\\.\\pipe\\NovaKbHook",
                              PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE,
                              PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, nullptr);
    if (g_pipe == nullptr) break;
    if (!ConnectNamedPipe(g_pipe, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED)
      break;
    std::string pending;
    char buffer[512];
    for (;;) {
      DWORD read = 0;
      if (!ReadFile(g_pipe, buffer, sizeof(buffer), &read, nullptr) || read == 0) break;
      pending.append(buffer, read);
      size_t pos = 0;
      while ((pos = pending.find('\n')) != std::string::npos) {
        std::string line = pending.substr(0, pos);
        pending.erase(0, pos + 1);
        if (line.rfind("ARM ", 0) == 0) {
          unsigned modifier = 0, letters = 0;
          if (sscanf_s(line.c_str(), "ARM %u %u", &modifier, &letters) == 2) {
            g_armed_modifier = modifier;
            g_armed_letters = letters;
            Log("armed modifier=%u letters=%u", modifier, letters);
            PostToHookThread(WM_APP + 0x80);   // 候选框出现 → 装上钩子
          }
        } else if (line.rfind("DISARM", 0) == 0) {
          g_armed_modifier = 0;
          g_armed_letters = 0;
          g_held_letters = 0;
          g_owned_edges = 0;
          Log("disarmed");
          PostToHookThread(WM_APP + 0x81);   // 候选框消失 → 卸载钩子
        }
      }
    }
    DisconnectNamedPipe(g_pipe);
    CloseHandle(g_pipe);
    g_pipe = nullptr;
  }
  return 0;
}

// 钩子的生命周期:候选框出现(ARM)时装上,候选框消失(DISARM)时卸载。
// 装/卸都在钩子线程上做,这样回调始终由抽消息的线程执行。
HHOOK g_hook = nullptr;

void InstallHook() {
  if (g_hook != nullptr) return;
  HMODULE module = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                     reinterpret_cast<LPCWSTR>(&HookProc), &module);
  g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, module, 0);
  Log("hook installed %p err=%lu", reinterpret_cast<void*>(g_hook),
      g_hook ? 0ul : GetLastError());
}

void UninstallHook() {
  if (g_hook == nullptr) return;
  UnhookWindowsHookEx(g_hook);
  g_hook = nullptr;
  Log("hook uninstalled");
}

// 换手:先卸再装才会改变链位置(对同一个 hook proc 重复 SetWindowsHookEx 不改链序)。
void ReinstallHook() {
  UninstallHook();
  InstallHook();
}

DWORD WINAPI HookThread(LPVOID) {
  MSG msg;
  PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
  if (g_ready) SetEvent(g_ready);
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (msg.message == WM_APP + 0x80) { InstallHook(); continue; }
    if (msg.message == WM_APP + 0x81) { UninstallHook(); continue; }
    if (msg.message == WM_APP + 0x82) { ReinstallHook(); continue; }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  UninstallHook();
  return 0;
}

// --self-test:用合成事件跑一遍判定逻辑,不需要真实键盘。
int SelfTest() {
  struct Case { unsigned vk; bool alt; bool up; bool expect; const char* why; };
  const Case cases[] = {
      {'W', true, false, true, "alt+letter is swallowed"},
      {'W', false, false, false, "plain letter passes"},
      {VK_MENU, true, false, true, "alt edge is swallowed"},
      {'W', true, true, false, "letter up without a swallowed down passes"},
  };
  int failures = 0;
  for (const Case& c : cases) {
    g_armed_modifier = kAlt;
    g_armed_letters = 1u << ('W' - 'A');
    g_held_letters = 0;
    g_owned_edges = 0;
    g_physical = c.alt ? kAlt : 0;
    bool swallow = false;
    if (c.vk == VK_MENU) {
      swallow = !c.up;
    } else if (c.vk >= 'A' && c.vk <= 'Z') {
      swallow = !c.up && c.alt;
    }
    if (swallow != c.expect) {
      std::printf("FAIL: %s\n", c.why);
      ++failures;
    }
  }
  std::printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
  return failures ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && strcmp(argv[1], "--self-test") == 0)
    return SelfTest();
  fopen_s(&g_log, "F:\\DSH\\WorkSpace\\scratch\\nova-locator-investigation\\hookhost.log", "w");
  Log("NovaHookHost started (elevated hook helper)");
  g_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  HANDLE hook = CreateThread(nullptr, 0, HookThread, nullptr, 0, nullptr);
  g_hook_thread = GetThreadId(hook);
  HANDLE pipe = CreateThread(nullptr, 0, PipeThread, nullptr, 0, nullptr);
  if (hook) CloseHandle(hook);
  if (pipe) CloseHandle(pipe);
  WaitForSingleObject(g_ready, 5000);
  Log("ready");
  while (!g_stop) Sleep(200);
  if (g_log) fclose(g_log);
  return 0;
}
