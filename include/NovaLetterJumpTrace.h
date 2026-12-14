#pragma once
// Nova 字母定位诊断 trace：默认关闭、显式开关、只记匿名类别/状态/计数。
//
// 目的：在真实 Windows
// 宿主上回答——按键有没有进入定位路由、被判否还是被授权吞掉、 pfEaten
// 取值、Preserve/Unpreserve 结果、派发归属与次数、候选集合大小。
//
// 隐私约束（硬性，改这个文件前先读）：
//   * 不写具体字母/字符、扫描码、输入文本、候选文本、上屏内容、窗口标题，
//     也不写能还原输入的精确时序。
//   * 只写：事件类别/阶段、修饰键掩码、布尔状态、计数、进程名。
//   * 区分「哪个键」只能写 keyclass=letter|modifier|other；候选集合只写
//   setsize=<数字>。
//   * 每行的字段名来自固定白名单，测试会校验白名单之外的字段不存在。
//
// 开关：HKCU\Software\Nova\NovaLetterJumpTrace（REG_DWORD，1=开，其它=关，缺失=关）。
//   读法沿用 include/NovaOptions.h 的 read_letter_jump_view：先 KEY_WOW64_64KEY
//   再 KEY_WOW64_32KEY。开关最多 3 秒内生效（TTL 缓存）；关闭态每次调用只有一次
//   时间读和两次原子读：不写文件、不格式化、不分配。
//
// 输出：%TEMP%\rime.nova\nova_letter_trace.log（追加写，每行一条）。日志目录不存在
//   就不写、不创建、不报错。只用 Win32 + 标准库，没有第三方依赖。
//
// 这些工程用 /Zc:threadSafeInit- 编译，函数里的 static 初始化不是线程安全的，
// 所以状态放在命名空间级的 inline 变量里（见 include/NovaDiagLog.h 的做法）。
#include <windows.h>

#include <atomic>
#include <mutex>
#include <string>

namespace nova {
namespace trace {

// ---------------------------------------------------------------------------
// 开关
// ---------------------------------------------------------------------------

// 开关读取函数。生产读注册表，测试注入假的读取函数（不碰本机注册表）。
using SwitchReader = bool (*)(void* context);

inline std::atomic<SwitchReader> g_reader{nullptr};
inline std::atomic<void*> g_reader_context{nullptr};
inline std::atomic<bool> g_enabled{false};
inline std::atomic<unsigned long long> g_checked_at{0};
inline std::atomic<unsigned long long> g_event_total{0};
inline std::atomic<bool> g_header_pending{true};
inline std::mutex g_mutex;
inline unsigned long long g_process_start = GetTickCount64();

// 开关 TTL：最多 3 秒内生效。
constexpr unsigned long long kSwitchTtlMs = 3000;

// 每 256 条事件写一次会话汇总计数。
constexpr unsigned long long kSummaryEvery = 256;

enum CountSlot {
  kCountKeyEntry = 0,
  kCountDecision,
  kCountDispatch,
  kCountPreserved,
  kCountPreserveCounts,
  kCountState,
  kCountSlotTotal
};

inline unsigned long long g_counts[kCountSlotTotal] = {0};

// 注册表开关：HKCU\Software\Nova\NovaLetterJumpTrace（REG_DWORD，1=开）。
inline bool ReadSwitchFromRegistry() {
  for (REGSAM view : {KEY_WOW64_64KEY, KEY_WOW64_32KEY}) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Nova", 0,
                      KEY_QUERY_VALUE | view, &key) != ERROR_SUCCESS)
      continue;
    DWORD value = 0;
    DWORD size = sizeof(value);
    DWORD type = 0;
    const LSTATUS status =
        RegQueryValueExW(key, L"NovaLetterJumpTrace", nullptr, &type,
                         reinterpret_cast<LPBYTE>(&value), &size);
    RegCloseKey(key);
    if (status == ERROR_SUCCESS && type == REG_DWORD && size == sizeof(value))
      return value == 1;
  }
  return false;
}

// 立刻重新读一次开关缓存。生产靠 TTL 生效，这个是给测试用的确定性入口。
inline void InvalidateSwitchCache() {
  g_checked_at.store(0, std::memory_order_relaxed);
  g_enabled.store(false, std::memory_order_relaxed);
}

// 注入假的开关读取函数（测试用）；传 nullptr 恢复读注册表。
inline void SetSwitchReader(SwitchReader reader, void* context) {
  g_reader.store(reader, std::memory_order_relaxed);
  g_reader_context.store(context, std::memory_order_relaxed);
  InvalidateSwitchCache();
}

// 关闭时是常数级空操作：一次时间读 + 两次原子读，没有 I/O、没有分配。
inline bool Enabled() {
  const unsigned long long now = GetTickCount64();
  const unsigned long long last = g_checked_at.load(std::memory_order_relaxed);
  if (last == 0 || now - last >= kSwitchTtlMs) {
    const SwitchReader reader = g_reader.load(std::memory_order_relaxed);
    const bool value =
        reader ? reader(g_reader_context.load(std::memory_order_relaxed))
               : ReadSwitchFromRegistry();
    g_enabled.store(value, std::memory_order_relaxed);
    g_checked_at.store(now, std::memory_order_relaxed);
    return value;
  }
  return g_enabled.load(std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// 行格式
// ---------------------------------------------------------------------------

inline void AppendField(std::string& out, const char* key, const char* value) {
  out += key;
  out += '=';
  out += value;
  out += ' ';
}

inline void AppendInt(std::string& out, const char* key, long long value) {
  char buffer[24] = {0};
  const int written =
      _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%lld", value);
  out += key;
  out += '=';
  if (written > 0)
    out.append(buffer, static_cast<size_t>(written));
  out += ' ';
}

inline void AppendBool(std::string& out, const char* key, bool value) {
  AppendField(out, key, value ? "1" : "0");
}

// 每行都带进程内毫秒数和 PID。
inline void AppendPrefix(std::string& out) {
  AppendInt(out, "ts_ms_since_process_start",
            static_cast<long long>(GetTickCount64() - g_process_start));
  AppendInt(out, "pid", static_cast<long long>(GetCurrentProcessId()));
}

// 日志目录：%TEMP%\rime.nova。目录不存在就不写、不创建、不报错。
inline bool TraceDirectory(std::wstring& directory) {
  wchar_t buffer[MAX_PATH] = {0};
  const DWORD length =
      ExpandEnvironmentStringsW(L"%TEMP%\\rime.nova", buffer, MAX_PATH);
  if (length == 0 || length > MAX_PATH)
    return false;
  directory.assign(buffer);
  const DWORD attributes = GetFileAttributesW(directory.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES &&
         (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// 追加写一行。调用方持有 g_mutex。
inline void WriteLineLocked(const std::string& line) {
  std::wstring directory;
  if (!TraceDirectory(directory))
    return;
  const std::wstring path = directory + L"\\nova_letter_trace.log";
  const DWORD saved_error = GetLastError();
  HANDLE file =
      CreateFileW(path.c_str(), FILE_APPEND_DATA,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                  nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file != INVALID_HANDLE_VALUE) {
    std::string payload = line;
    payload += "\r\n";
    DWORD written = 0;
    WriteFile(file, payload.data(), static_cast<DWORD>(payload.size()),
              &written, nullptr);
    CloseHandle(file);
  }
  SetLastError(saved_error);
}

// 每个进程写一次自己的进程名（宿主应用名），方便分辨是哪个应用触发。
inline void WriteHeaderLocked() {
  if (!g_header_pending.exchange(false))
    return;
  wchar_t path[MAX_PATH] = {0};
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  wchar_t* base = path;
  for (wchar_t* cursor = path; *cursor; ++cursor)
    if (*cursor == L'\\' || *cursor == L'/')
      base = cursor + 1;
  // 去掉 .exe 后缀：只留进程名，不把文件后缀混进日志。
  wchar_t* dot = nullptr;
  for (wchar_t* cursor = base; *cursor; ++cursor)
    if (*cursor == L'.')
      dot = cursor;
  if (dot != nullptr && wcslen(dot) == 4)
    *dot = L'\0';
  char name[MAX_PATH] = {0};
  if (WideCharToMultiByte(CP_UTF8, 0, base, -1, name, sizeof(name), nullptr,
                          nullptr) == 0)
    name[0] = '\0';
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "session_header");
  AppendField(line, "proc", name);
  WriteLineLocked(line);
}

// 会话汇总计数。调用方持有 g_mutex。
inline void WriteSummaryLocked() {
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "session_summary");
  AppendInt(line, "count_key_entry",
            static_cast<long long>(g_counts[kCountKeyEntry]));
  AppendInt(line, "count_decision",
            static_cast<long long>(g_counts[kCountDecision]));
  AppendInt(line, "count_dispatch",
            static_cast<long long>(g_counts[kCountDispatch]));
  AppendInt(line, "count_preserved",
            static_cast<long long>(g_counts[kCountPreserved]));
  AppendInt(line, "count_preserve_counts",
            static_cast<long long>(g_counts[kCountPreserveCounts]));
  AppendInt(line, "count_state", static_cast<long long>(g_counts[kCountState]));
  AppendInt(
      line, "count_events",
      static_cast<long long>(g_event_total.load(std::memory_order_relaxed)));
  WriteLineLocked(line);
}

// 计数，并在到量时写一次汇总。调用方持有 g_mutex。
inline void CountEventLocked(CountSlot slot) {
  ++g_counts[slot];
  const unsigned long long total =
      g_event_total.fetch_add(1, std::memory_order_relaxed) + 1;
  if (total % kSummaryEvery == 0)
    WriteSummaryLocked();
}

// ---------------------------------------------------------------------------
// 事件
// ---------------------------------------------------------------------------

// 按键入口：只记阶段、键类别和修饰键掩码。
inline void KeyEntry(const char* phase,
                     const char* keyclass,
                     unsigned configured_mod,
                     unsigned physical_mod,
                     bool key_up) {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "key_entry");
  AppendField(line, "phase", phase);
  AppendField(line, "keyclass", keyclass);
  AppendInt(line, "configured_mod", static_cast<long long>(configured_mod));
  AppendInt(line, "physical_mod", static_cast<long long>(physical_mod));
  AppendField(line, "edge", key_up ? "up" : "down");
  WriteHeaderLocked();
  WriteLineLocked(line);
  CountEventLocked(kCountKeyEntry);
}

// 路由判定：记判否/吞掉的类别和布尔状态，不记是哪个字母。
inline void Decision(const char* decision,
                     bool authorized,
                     bool allowed,
                     bool eaten) {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "route_decision");
  AppendField(line, "decision", decision);
  AppendBool(line, "authorized", authorized);
  AppendBool(line, "allowed", allowed);
  AppendBool(line, "pfEaten", eaten);
  WriteHeaderLocked();
  WriteLineLocked(line);
  CountEventLocked(kCountDecision);
}

// 最高优先级钩子:记下"为什么放行"以及当时的修饰键数值。
// 只记类别和掩码数字,不记字母/扫描码(与其它字段同一隐私约束)。
inline void Hook(const char* reason,
                 const char* keyclass,
                 unsigned configured,
                 unsigned physical) {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "hook");
  AppendField(line, "decision", reason);
  AppendField(line, "keyclass", keyclass);
  AppendInt(line, "configured_mod", static_cast<long long>(configured));
  AppendInt(line, "physical_mod", static_cast<long long>(physical));
  WriteHeaderLocked();
  WriteLineLocked(line);
  CountEventLocked(kCountDecision);
}

// 派发：记派发归属和候选集合大小。
inline void Dispatch(const char* phase, int setsize) {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "dispatch");
  AppendField(line, "dispatch", "1");
  AppendField(line, "dispatch_phase", phase);
  AppendField(line, "dispatch_owner", "ime");
  AppendInt(line, "setsize", static_cast<long long>(setsize));
  WriteHeaderLocked();
  WriteLineLocked(line);
  CountEventLocked(kCountDispatch);
}

// 早退未派发：只记原因类别和候选集合大小。
inline void DispatchSkipped(const char* reason, int setsize) {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "dispatch_skipped");
  AppendField(line, "dispatch_skipped", reason);
  AppendInt(line, "setsize", static_cast<long long>(setsize));
  WriteHeaderLocked();
  WriteLineLocked(line);
  CountEventLocked(kCountDispatch);
}

// Preserved 回调：只记组号（修饰键组），不记字母下标。
inline void Preserved(int group, bool authorized, bool eaten, bool dispatched) {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "preserved");
  AppendField(line, "preserved_enter", "1");
  AppendInt(line, "preserved_guid_group", static_cast<long long>(group));
  AppendBool(line, "preserved_authorized", authorized);
  AppendBool(line, "preserved_pfEaten", eaten);
  AppendBool(line, "preserved_dispatched", dispatched);
  WriteHeaderLocked();
  WriteLineLocked(line);
  CountEventLocked(kCountPreserved);
}

// Preserve/Unpreserve 计数：每次刷新一条汇总行，不逐字母逐条。
inline void PreserveCounts(unsigned preserve_attempt,
                           unsigned preserve_ok,
                           unsigned preserve_fail,
                           unsigned unpreserve_attempt,
                           unsigned unpreserve_ok,
                           unsigned unpreserve_fail) {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "preserve_counts");
  AppendInt(line, "preserve_attempt", static_cast<long long>(preserve_attempt));
  AppendInt(line, "preserve_ok", static_cast<long long>(preserve_ok));
  AppendInt(line, "preserve_fail", static_cast<long long>(preserve_fail));
  AppendInt(line, "unpreserve_attempt",
            static_cast<long long>(unpreserve_attempt));
  AppendInt(line, "unpreserve_ok", static_cast<long long>(unpreserve_ok));
  AppendInt(line, "unpreserve_fail", static_cast<long long>(unpreserve_fail));
  WriteHeaderLocked();
  WriteLineLocked(line);
  CountEventLocked(kCountPreserveCounts);
}

// 焦点变化。
inline void Focus(bool foreground, unsigned configured_mod, int setsize) {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "focus_change");
  AppendBool(line, "state", foreground);
  AppendInt(line, "configured_mod", static_cast<long long>(configured_mod));
  AppendInt(line, "setsize", static_cast<long long>(setsize));
  WriteHeaderLocked();
  WriteLineLocked(line);
  CountEventLocked(kCountState);
}

// 组字状态迁移：composition_start / composition_commit / composition_abort。
inline void Composition(const char* what,
                        unsigned configured_mod,
                        int setsize) {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", what);
  AppendInt(line, "configured_mod", static_cast<long long>(configured_mod));
  AppendInt(line, "setsize", static_cast<long long>(setsize));
  WriteHeaderLocked();
  WriteLineLocked(line);
  CountEventLocked(kCountState);
}

// 钩子武装阻塞：只写「已满足条件的位掩码」，缺哪一位就是被哪个条件挡住。
//   0x001 valid  0x002 scope/候选集  0x004 hasFocus  0x008 !aborted
//   0x010 composing  0x020 !ascii  0x040 键盘可用  0x080 开关键盘
//   0x100 钩子设置  0x200 跳转窗口  0x400 非提权接管
inline void ArmBlock(unsigned satisfied, unsigned configured_mod, int setsize) {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "hook_arm_block");
  AppendInt(line, "blocked", static_cast<long long>(satisfied));
  AppendInt(line, "configured_mod", static_cast<long long>(configured_mod));
  AppendInt(line, "setsize", static_cast<long long>(setsize));
  WriteHeaderLocked();
  WriteLineLocked(line);
  CountEventLocked(kCountState);
}

// 钩子请 UI 线程跳转时的阻塞点：位掩码含义
//   0x1 跳转上下文非空  0x2 授权通过  0x4 字母在候选集内(或接管全部)
inline void JumpBlock(unsigned satisfied, unsigned configured_mod, int setsize) {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string line;
  AppendPrefix(line);
  AppendField(line, "event", "hook_jump_block");
  AppendInt(line, "blocked", static_cast<long long>(satisfied));
  AppendInt(line, "configured_mod", static_cast<long long>(configured_mod));
  AppendInt(line, "setsize", static_cast<long long>(setsize));
  WriteHeaderLocked();
  WriteLineLocked(line);
  CountEventLocked(kCountState);
}

// 手动写一次会话汇总计数。
inline void Summary() {
  if (!Enabled())
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  WriteSummaryLocked();
}

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------

// 键类别：只分字母/修饰键/其它，不分具体哪个键。
inline const char* KeyClass(WPARAM wparam) {
  if (wparam >= 'A' && wparam <= 'Z')
    return "letter";
  switch (wparam) {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
    case VK_CAPITAL:
      return "modifier";
    default:
      return "other";
  }
}

// 候选集合大小：只写个数，不写是哪些字母。
template <typename Letters>
inline int LetterSetSize(const Letters& letters) {
  int size = 0;
  for (bool value : letters)
    size += value ? 1 : 0;
  return size;
}

// IBus 掩码（4=Ctrl，8=Alt，12=Ctrl+Alt）→ trace 掩码（1=Ctrl，2=Alt）。
inline unsigned MaskFromIbus(unsigned ibus_mask) {
  return ((ibus_mask & 4u) ? 1u : 0u) | ((ibus_mask & 8u) ? 2u : 0u);
}

}  // namespace trace
}  // namespace nova
