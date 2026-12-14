#pragma once
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <NovaKeyHook.h>
#include <shellapi.h>
#include <aclapi.h>
#include <sddl.h>
#include <cstring>
#include <stdint.h>
#include <array>
#include <string>
#include <vector>

namespace nova {
namespace keyhookhost {
constexpr wchar_t kWindowClass[] = L"NovaKeyHookHost.v3";
constexpr UINT kWakeMessage = WM_APP + 0x6d;
constexpr UINT_PTR kTimerId = 0x4e48;
constexpr DWORD kSnapshotTag = 0x4e4b4831, kPollTag = 0x4e4b4832,
                kStopTag = 0x4e4b4833, kPingTag = 0x4e4b4834, kVersion = 3;
constexpr DWORD kScopeMatched = 0, kScopeAll = 1, kCtrl = 1, kAlt = 2,
                kShift = 4, kWin = 8, kAltGr = 16, kTtlMs = 1000;
enum EventKind : DWORD { kNoEvent = 0, kChord = 1, kOwnedEdge = 2 };
#pragma pack(push, 1)
struct Snapshot {
  DWORD size, version, pid, session;
  uint64_t reply, foreground;
  DWORD foreground_pid;
  uint64_t token, birth;
  uint32_t sequence;
  DWORD armed, modifier, scope, mask;
};
struct PollRequest {
  DWORD size, version, pid, reserved;
  uint64_t reply, token, birth;
  uint32_t sequence;
};
struct StopRequest {
  DWORD size, version, pid, session;
};
struct RpcRequest {
  DWORD magic, version, tag, bytes;
  uint64_t sender, nonce, deadline;
  BYTE payload[sizeof(Snapshot)];
};
struct RpcResponse {
  DWORD magic, version;
  uint64_t nonce;
  DWORD value, reserved;
};
#pragma pack(pop)
static_assert(sizeof(Snapshot) == 72, "cross-bitness snapshot layout");
static_assert(sizeof(PollRequest) == 44, "cross-bitness poll layout");
constexpr DWORD kRpcMagic = 0x4e485250;
inline bool ValidRpc(const RpcRequest& request, DWORD actual_pid) {
  if (request.magic != kRpcMagic || request.version != kVersion ||
      !request.nonce || !actual_pid)
    return false;
  DWORD expected = request.tag == kSnapshotTag ? sizeof(Snapshot)
                   : request.tag == kPollTag   ? sizeof(PollRequest)
                   : (request.tag == kStopTag || request.tag == kPingTag)
                       ? sizeof(StopRequest)
                       : 0;
  if (!expected || request.bytes != expected)
    return false;
  DWORD claimed = 0;
  std::memcpy(&claimed, request.payload + sizeof(DWORD) * 2, sizeof(claimed));
  return claimed == actual_pid;
}
inline bool ValidOptions(DWORD modifier, DWORD scope, DWORD mask) {
  return (modifier == kCtrl || modifier == kAlt) && scope <= kScopeAll &&
         (mask & ~0x03ffffffu) == 0;
}
inline bool Newer(uint32_t value, uint32_t previous) {
  return value != 0 && static_cast<int32_t>(value - previous) > 0;
}
inline DWORD WakeToken(uint64_t token) {
  return static_cast<DWORD>(token) ^ static_cast<DWORD>(token >> 32);
}
inline unsigned KeySlot(DWORD vk, bool extended) {
  return (vk & 255u) * 2u + (extended ? 1u : 0u);
}
inline DWORD CanonicalKey(DWORD vk, bool extended, DWORD scan = 0) {
  if (vk == VK_CONTROL)
    return extended ? VK_RCONTROL : VK_LCONTROL;
  if (vk == VK_MENU)
    return extended ? VK_RMENU : VK_LMENU;
  if (vk == VK_SHIFT)
    return scan == 0x36 ? VK_RSHIFT : VK_LSHIFT;
  return vk;
}
inline DWORD ModifierGroup(DWORD vk) {
  if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL)
    return kCtrl;
  if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU)
    return kAlt;
  if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT)
    return kShift;
  if (vk == VK_LWIN || vk == VK_RWIN)
    return kWin;
  return 0;
}
struct KeyEvent {
  DWORD vk = 0, scan = 0;
  bool extended = false, up = false;

  bool Read(const KBDLLHOOKSTRUCT& key, WPARAM message) {
    if (keyhook::ShouldBypass(key))
      return false;
    vk = key.vkCode;
    scan = key.scanCode;
    extended = (key.flags & LLKHF_EXTENDED) != 0;
    up = message == WM_KEYUP || message == WM_SYSKEYUP;
    return true;
  }
};
struct Decision {
  bool swallow = false;
  EventKind event = kNoEvent;
  int letter = -1;
};
// This exact state machine runs inside the production callback and in tests.
struct KeyState {
  std::array<bool, 256> down{};
  std::array<bool, 512> owned{};
  void Reset() {
    down.fill(false);
    owned.fill(false);
  }
  DWORD Physical() const {
    DWORD mask = 0;
    for (DWORD vk : {DWORD(VK_LCONTROL), DWORD(VK_RCONTROL), DWORD(VK_LMENU),
                     DWORD(VK_RMENU), DWORD(VK_LSHIFT), DWORD(VK_RSHIFT),
                     DWORD(VK_LWIN), DWORD(VK_RWIN)})
      if (down[vk])
        mask |= ModifierGroup(vk);
    if (down[VK_RMENU] && (mask & kCtrl))
      mask |= kAltGr;
    return mask;
  }
  Decision Process(const KeyEvent& e,
                   DWORD modifier,
                   DWORD scope,
                   DWORD mask,
                   bool active,
                   bool can_queue = true) {
    Decision result;
    if (e.vk > 255)
      return result;
    if (!active || !ValidOptions(modifier, scope, mask)) {
      Reset();
      return result;
    }
    const DWORD vk = CanonicalKey(e.vk, e.extended, e.scan);
    const unsigned slot = KeySlot(vk, e.extended);
    const DWORD group = ModifierGroup(vk);
    if (group)
      down[vk] = !e.up;
    const bool was_owned = owned[slot];
    if (e.up) {
      if (!was_owned)
        return result;
      // A release already owned is never leaked because a queue is full.
      owned[slot] = false;
      result.swallow = true;
      if (group && can_queue)
        result.event = kOwnedEdge;
      return result;
    }
    if (was_owned && group) {
      result.swallow = true;
      return result;
    }
    if (group) {
      if (group != modifier || Physical() != modifier || !can_queue)
        return result;
      result.swallow = true;
      result.event = kOwnedEdge;
    } else if (vk >= 'A' && vk <= 'Z') {
      if (was_owned && Physical() != modifier) {
        result.swallow = true;
        return result;
      }
      if (Physical() != modifier || !can_queue ||
          (scope == kScopeMatched && !(mask & (1u << (vk - 'A')))))
        return result;
      result.swallow = true;
      result.event = kChord;
      result.letter = static_cast<int>(vk - 'A');
    }
    if (result.swallow)
      owned[slot] = true;
    return result;
  }
};
struct Identity {
  DWORD pid = 0;
  uint64_t reply = 0, token = 0, birth = 0;
  bool operator==(const Identity& b) const {
    return pid == b.pid && reply == b.reply && token == b.token &&
           birth == b.birth;
  }
};
struct EventQueue {
  struct Entry {
    uint32_t sequence = 0;
    DWORD value = 0;
  };
  std::array<Entry, 64> entries{};
  unsigned head = 0, count = 0;
  uint32_t next = 0;
  Identity identity;
  void Reset(const Identity& id = {}) {
    identity = id;
    head = count = 0;
    next = 0;
  }
  bool Push(DWORD value, uint32_t& sequence) {
    if (!value || count == entries.size())
      return false;
    if (++next == 0)
      ++next;
    sequence = next;
    entries[(head + count) % entries.size()] = {next, value};
    ++count;
    return true;
  }
  DWORD Pop(const Identity& id, uint32_t sequence) {
    if (!(id == identity) || !count)
      return 0;
    if (sequence == 0 ? ((entries[head].value & 3) != kOwnedEdge)
                      : entries[head].sequence != sequence)
      return 0;
    const DWORD value = entries[head].value;
    head = (head + 1) % entries.size();
    --count;
    return value;
  }
};
struct Lease {
  Identity identity;
  uint32_t sequence = 0;
  DWORD updated = 0;
  bool armed = false;
  bool Live(DWORD now, bool focused, bool process_alive) const {
    return armed && focused && process_alive && now - updated <= kTtlMs;
  }
  bool Accept(const Identity& id,
              uint32_t seq,
              DWORD now,
              bool arm,
              bool old_live) {
    if (!id.pid || !id.reply || !id.token || !id.birth || !seq)
      return false;
    if (!(id == identity)) {
      if (old_live)
        return false;
      identity = id;
      sequence = 0;
    }
    if (!Newer(seq, sequence))
      return false;
    sequence = seq;
    updated = now;
    armed = arm;
    return true;
  }
  void Reset() { *this = Lease{}; }
};
inline DWORD PackEvent(EventKind kind, DWORD vk, bool up, bool extended) {
  return kind == kChord ? (kChord | ((vk - 'A') << 12))
                        : (kOwnedEdge | ((vk & 255) << 2) |
                           (up ? 1u << 10 : 0) | (extended ? 1u << 11 : 0));
}
inline int RunSelfTest() {
  unsigned checks = 0;
  const auto check = [&](bool value) {
    ++checks;
    return value;
  };
  for (DWORD modifier : {kCtrl, kAlt}) {
    for (DWORD vk : modifier == kCtrl
                        ? std::initializer_list<DWORD>{VK_LCONTROL, VK_RCONTROL}
                        : std::initializer_list<DWORD>{VK_LMENU, VK_RMENU}) {
      KeyState state;
      const bool extended = vk == VK_RCONTROL || vk == VK_RMENU;
      KeyEvent edge{vk, 0, extended, false};
      if (!check(state.Process(edge, modifier, 0, 1, true).event == kOwnedEdge))
        return 1;
      if (!check(state.Process(edge, modifier, 0, 1, true).event == kNoEvent))
        return 2;
      if (!check(state.Process({'A'}, modifier, 0, 1, true).event == kChord))
        return 3;
      if (!check(state.Process({'A'}, modifier, 0, 1, true).event == kChord))
        return 4;
      if (!check(!state.Process({'B'}, modifier, 0, 1, true).swallow))
        return 5;
      if (!check(state.Process({'B'}, modifier, 1, 1, true).event == kChord))
        return 6;
      if (!check(state.Process({'B', 0, false, true}, modifier, 1, 1, true)
                     .swallow))
        return 7;
      if (!check(!state.Process({'C', 0, false, true}, modifier, 0, 1, true)
                      .swallow))
        return 8;
      edge.up = true;
      if (!check(state.Process(edge, modifier, 0, 1, true).event == kOwnedEdge))
        return 9;
      if (!check(!state.Process(edge, modifier, 0, 1, true).swallow))
        return 10;
      if (!check(state.Process({'A', 0, false, true}, modifier, 0, 1, true)
                     .swallow))
        return 11;
      for (DWORD extra : {DWORD(VK_LSHIFT), DWORD(VK_RSHIFT), DWORD(VK_LWIN),
                          DWORD(VK_RWIN)}) {
        state.Reset();
        state.down[vk] = true;
        state.down[extra] = true;
        if (!check(!state.Process({'A'}, modifier, 0, 1, true).swallow))
          return 12;
      }
      state.Reset();
      state.down[vk] = true;
      KeyEvent key;
      if (!check(!key.Read({'A', 0, LLKHF_INJECTED, 0, 0}, WM_KEYDOWN)))
        return 13;
      if (!check(!state.Process({'A'}, modifier, 0, 1, false).swallow &&
                 !state.Physical()))
        return 14;
      state.down[vk] = true;
      if (!check(!state.Process({'A'}, modifier, 0, 1, true, false).swallow))
        return 15;
    }
  }
  KeyState remote;
  const DWORD remoteMask = 1u << ('W' - 'A');
  const auto remoteKey = [&](DWORD vk, DWORD scan, DWORD flags, WPARAM message) {
    KeyEvent event;
    return event.Read({vk, scan, flags, 0, 0}, message)
               ? remote.Process(event, kAlt, kScopeMatched, remoteMask, true)
               : Decision{};
  };
  if (!check(remoteKey(VK_LMENU, 0x38, LLKHF_INJECTED | LLKHF_ALTDOWN,
                       WM_SYSKEYDOWN).event == kOwnedEdge &&
             remoteKey('W', 0x11, LLKHF_INJECTED | LLKHF_ALTDOWN,
                       WM_SYSKEYDOWN).event == kChord &&
             remoteKey('W', 0x11, LLKHF_INJECTED | LLKHF_ALTDOWN | LLKHF_UP,
                       WM_SYSKEYUP).swallow &&
             remoteKey(VK_LMENU, 0x38, LLKHF_INJECTED | LLKHF_UP,
                       WM_KEYUP).event == kOwnedEdge &&
             remote.Physical() == 0))
    return 39;
  KeyState sides;
  sides.down[VK_LCONTROL] = sides.down[VK_RCONTROL] = true;
  sides.Process({VK_LCONTROL, 0, false, true}, kCtrl, 0, 1, true);
  if (!check(sides.Physical() == kCtrl))
    return 16;
  sides.down[VK_RMENU] = true;
  if (!check((sides.Physical() & kAltGr) &&
             !sides.Process({'A'}, kCtrl, 1, 1, true).swallow))
    return 17;
  sides.Reset();
  sides.down[VK_LSHIFT] = true;
  if (!check(!sides.Process({VK_LCONTROL}, kCtrl, 0, 1, true).swallow))
    return 18;
  sides.Reset();
  sides.Process({VK_LCONTROL}, kCtrl, 0, 1, true);
  if (!check(!sides.Process({VK_RCONTROL, 0, true, true}, kCtrl, 0, 1, true)
                  .swallow))
    return 19;
  if (!check(
          sides.Process({VK_LCONTROL, 0, false, true}, kCtrl, 0, 1, true, false)
              .swallow))
    return 20;
  Identity a{1, 2, 3, 4}, b{1, 2, 5, 4}, recycled{1, 2, 3, 6};
  Lease lease;
  if (!check(lease.Accept(a, 10, 20, true, false)))
    return 21;
  if (!check(!lease.Accept(a, 10, 21, true, false)))
    return 22;
  if (!check(!lease.Accept(b, 1, 21, true, true)))
    return 23;
  if (!check(lease.Accept(b, 1, 2000, true, false) && lease.sequence == 1))
    return 24;
  if (!check(!lease.Live(2000, false, true) && !lease.Live(2000, true, false)))
    return 25;
  if (!check(lease.Live(3000, true, true) && !lease.Live(3001, true, true)))
    return 26;
  if (!check(lease.Accept(recycled, 1, 4000, true, false)))
    return 27;
  EventQueue queue;
  queue.Reset(a);
  uint32_t first = 0, second = 0;
  const DWORD edge = PackEvent(kOwnedEdge, VK_LCONTROL, false, false);
  const DWORD chord = PackEvent(kChord, 'Z', false, false);
  if (!check(queue.Push(edge, first) && queue.Push(chord, second)))
    return 28;
  if (!check(!queue.Pop(b, first) && !queue.Pop(recycled, first)))
    return 29;
  if (!check(!queue.Pop(a, second)))
    return 30;
  if (!check(queue.Pop(a, 0) == edge && !queue.Pop(a, 0)))
    return 31;
  if (!check(queue.Pop(a, second) == chord && !queue.Pop(a, second)))
    return 32;
  queue.Reset(b);
  if (!check(queue.count == 0 && queue.next == 0 && !queue.Pop(a, first)))
    return 33;
  for (unsigned i = 0; i < 64; ++i)
    if (!check(queue.Push(edge, first)))
      return 34;
  if (!check(!queue.Push(chord, first)))
    return 35;
  lease.Reset();
  queue.Reset();
  sides.Reset();
  if (!check(!lease.armed && !queue.count && !sides.Physical()))
    return 36;
  if (!check(!ValidOptions(3, 0, 1) && !ValidOptions(1, 2, 1) &&
             !ValidOptions(1, 0, 1u << 26)))
    return 37;
  return checks > 100 ? 0 : 38;
}
namespace detail {
inline bool Random64(uint64_t& value) {
  using Fn = BOOLEAN(APIENTRY*)(PVOID, ULONG);
  HMODULE module = GetModuleHandleW(L"advapi32.dll");
  const auto fn =
      module ? reinterpret_cast<Fn>(GetProcAddress(module, "SystemFunction036"))
             : nullptr;
  return fn && fn(&value, sizeof(value)) && value && WakeToken(value);
}
inline uint64_t Birth(HANDLE process) {
  FILETIME c{}, e{}, k{}, u{};
  return GetProcessTimes(process, &c, &e, &k, &u)
             ? (uint64_t(c.dwHighDateTime) << 32) | c.dwLowDateTime
             : 0;
}
inline std::wstring InstallRoot() {
  const std::wstring subkey = std::wstring(L"Software") + wchar_t(92) + L"Nova";
  // Win32 WeaselSetup registers the 32-bit view; both client bitnesses agree.
  for (REGSAM view : {KEY_WOW64_32KEY, KEY_WOW64_64KEY}) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, subkey.c_str(), 0,
                      KEY_QUERY_VALUE | view, &key) != ERROR_SUCCESS)
      continue;
    wchar_t value[32768]{};
    DWORD size = sizeof(value), type = 0;
    const LONG status = RegQueryValueExW(key, L"WeaselRoot", nullptr, &type,
                                         reinterpret_cast<BYTE*>(value), &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_SZ || size < sizeof(wchar_t) ||
        size > sizeof(value) || size % sizeof(wchar_t) ||
        value[size / sizeof(wchar_t) - 1] != 0)
      continue;
    std::wstring root(value);
    while (!root.empty() && (root.back() == wchar_t(92) || root.back() == L'/'))
      root.pop_back();
    if (!root.empty())
      return root;
  }
  return {};
}
inline std::wstring FullPath(const std::wstring& path) {
  if (path.empty())
    return {};
  wchar_t value[32768]{};
  const DWORD n =
      GetFullPathNameW(path.c_str(), _countof(value), value, nullptr);
  return n && n < _countof(value) ? std::wstring(value, n) : std::wstring();
}
inline std::wstring InstalledFile(const wchar_t* name) {
  const auto root = InstallRoot();
  return root.empty() ? std::wstring() : FullPath(root + wchar_t(92) + name);
}
inline std::vector<BYTE> User(HANDLE process) {
  HANDLE token = nullptr;
  if (!OpenProcessToken(process, TOKEN_QUERY, &token))
    return {};
  DWORD n = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &n);
  std::vector<BYTE> user(n);
  if (!n || !GetTokenInformation(token, TokenUser, user.data(), n, &n))
    user.clear();
  CloseHandle(token);
  return user;
}
inline bool SameUser(HANDLE process) {
  auto a = User(process), b = User(GetCurrentProcess());
  return !a.empty() && !b.empty() &&
         EqualSid(reinterpret_cast<TOKEN_USER*>(a.data())->User.Sid,
                  reinterpret_cast<TOKEN_USER*>(b.data())->User.Sid);
}
inline bool SameSession(DWORD pid) {
  DWORD a = 0, b = 0;
  return ProcessIdToSessionId(pid, &a) &&
         ProcessIdToSessionId(GetCurrentProcessId(), &b) && a == b;
}
inline bool SameUserSession(DWORD pid) {
  if (!SameSession(pid))
    return false;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  const bool ok = process && SameUser(process);
  if (process)
    CloseHandle(process);
  return ok;
}
inline bool Elevated(HANDLE process) {
  HANDLE token = nullptr;
  TOKEN_ELEVATION value{};
  DWORD n = 0;
  if (!OpenProcessToken(process, TOKEN_QUERY, &token))
    return false;
  const bool ok =
      GetTokenInformation(token, TokenElevation, &value, sizeof(value), &n) &&
      value.TokenIsElevated;
  CloseHandle(token);
  return ok;
}
inline bool ImageHandle(HANDLE process, std::wstring& path) {
  wchar_t value[32768]{};
  DWORD n = _countof(value);
  if (!QueryFullProcessImageNameW(process, 0, value, &n))
    return false;
  path = FullPath(value);
  return !path.empty();
}
inline bool Image(DWORD pid, std::wstring& path) {
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  const bool ok = process && ImageHandle(process, path);
  if (process)
    CloseHandle(process);
  return ok;
}
inline bool InstalledImage(HANDLE process, const wchar_t* name) {
  const auto expected = InstalledFile(name);
  std::wstring actual;
  return !expected.empty() && ImageHandle(process, actual) &&
         !_wcsicmp(expected.c_str(), actual.c_str());
}
inline bool Alive(HANDLE process) {
  DWORD code = 0;
  return process && GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
}
inline HWND HelperWindow() {
  return FindWindowW(kWindowClass, nullptr);
}
inline HANDLE OpenHelper(HWND hwnd) {
  DWORD pid = 0;
  if (!IsWindow(hwnd) || !GetWindowThreadProcessId(hwnd, &pid) ||
      !SameSession(pid))
    return nullptr;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (process && Alive(process) &&
      InstalledImage(process, L"NovaKeyHookHost.exe") && SameUser(process) &&
      Elevated(process))
    return process;
  if (process)
    CloseHandle(process);
  return nullptr;
}
inline std::wstring PipeName(DWORD server_pid) {
  auto user = User(GetCurrentProcess());
  if (user.empty())
    return {};
  LPWSTR sid = nullptr;
  if (!ConvertSidToStringSidW(
          reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid, &sid))
    return {};
  DWORD session = 0;
  if (!ProcessIdToSessionId(GetCurrentProcessId(), &session)) {
    LocalFree(sid);
    return {};
  }
  const wchar_t slash = wchar_t(92);
  std::wstring name = std::wstring(2, slash) + L"." + slash + L"pipe" + slash +
                      L"NovaKeyHookHost.v3." + sid + L"." +
                      std::to_wstring(session) + L"." +
                      std::to_wstring(server_pid);
  LocalFree(sid);
  return name;
}
inline bool Transfer(HANDLE pipe,
                     bool write,
                     void* data,
                     DWORD bytes,
                     DWORD timeout,
                     HANDLE stop = nullptr) {
  OVERLAPPED operation{};
  operation.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!operation.hEvent)
    return false;
  DWORD transferred = 0;
  BOOL success = write ? WriteFile(pipe, data, bytes, &transferred, &operation)
                       : ReadFile(pipe, data, bytes, &transferred, &operation);
  if (!success && GetLastError() == ERROR_IO_PENDING) {
    HANDLE waits[] = {operation.hEvent, stop};
    const DWORD wait =
        WaitForMultipleObjects(stop ? 2 : 1, waits, FALSE, timeout);
    if (wait == WAIT_OBJECT_0)
      success = GetOverlappedResult(pipe, &operation, &transferred, FALSE);
    else {
      CancelIoEx(pipe, &operation);
      GetOverlappedResult(pipe, &operation, &transferred, TRUE);
      success = FALSE;
    }
  }
  CloseHandle(operation.hEvent);
  return success && transferred == bytes;
}
inline bool Send(HWND target,
                 HWND sender,
                 DWORD tag,
                 const void* data,
                 DWORD bytes,
                 DWORD timeout,
                 LRESULT* result = nullptr) {
  if (!data || !timeout || bytes > sizeof(Snapshot))
    return false;
  DWORD target_pid = 0;
  if (!IsWindow(target) || !GetWindowThreadProcessId(target, &target_pid))
    return false;
  const auto name = PipeName(target_pid);
  if (name.empty())
    return false;
  const DWORD start = GetTickCount();
  HANDLE pipe = CreateFileW(
      name.c_str(), FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, 0, nullptr,
      OPEN_EXISTING,
      FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
      nullptr);
  if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY) {
    if (!WaitNamedPipeW(name.c_str(), timeout))
      return false;
    pipe = CreateFileW(
        name.c_str(), FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, 0,
        nullptr, OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
        nullptr);
  }
  if (pipe == INVALID_HANDLE_VALUE)
    return false;
  DWORD server_pid = 0;
  bool ok = GetNamedPipeServerProcessId(pipe, &server_pid) &&
            server_pid == target_pid;
  RpcRequest request{};
  request.magic = kRpcMagic;
  request.version = kVersion;
  request.tag = tag;
  request.bytes = bytes;
  request.sender = reinterpret_cast<uintptr_t>(sender);
  request.deadline = GetTickCount64() + (timeout < 200 ? timeout : 200);
  ok = ok && Random64(request.nonce);
  std::memcpy(request.payload, data, bytes);
  const auto remaining = [&]() -> DWORD {
    const DWORD used = GetTickCount() - start;
    return used < timeout ? timeout - used : 0;
  };
  ok = ok && remaining() &&
       Transfer(pipe, true, &request, sizeof(request), remaining());
  RpcResponse response{};
  ok = ok && remaining() &&
       Transfer(pipe, false, &response, sizeof(response), remaining());
  ok = ok && response.magic == kRpcMagic && response.version == kVersion &&
       response.nonce == request.nonce && !response.reserved;
  ok = ok && remaining() &&
       Transfer(pipe, true, &response, sizeof(response), remaining());
  RpcResponse committed{};
  ok = ok && remaining() &&
       Transfer(pipe, false, &committed, sizeof(committed), remaining());
  ok = ok && committed.magic == kRpcMagic && committed.version == kVersion &&
       committed.nonce == request.nonce && !committed.reserved;
  // The server waits for this receipt before disconnecting and discarding
  // unread data.
  ok = ok && remaining() &&
       Transfer(pipe, true, &committed, sizeof(committed), remaining());
  response = committed;
  CloseHandle(pipe);
  if (ok && result)
    *result = response.value;
  return ok;
}
inline bool OwnWindow(HWND window) {
  DWORD pid = 0;
  return IsWindow(window) && GetWindowThreadProcessId(window, &pid) &&
         pid == GetCurrentProcessId();
}
}  // namespace detail
inline bool HostResponding(HWND owner) {
  const HWND window = detail::HelperWindow();
  HANDLE process = detail::OpenHelper(window);
  if (!process)
    return false;
  CloseHandle(process);
  DWORD session = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &session);
  StopRequest ping{sizeof(StopRequest), kVersion, GetCurrentProcessId(),
                   session};
  LRESULT response = 0;
  return detail::Send(window, owner, kPingTag, &ping, sizeof(ping), 100,
                      &response) &&
         response == 1;
}
inline bool LaunchElevatedHost(HWND owner) {
  if (!detail::OwnWindow(owner) ||
      !detail::InstalledImage(GetCurrentProcess(), L"NovaPlugins.exe"))
    return false;
  if (HostResponding(owner))
    return true;
  const auto exe = detail::InstalledFile(L"NovaKeyHookHost.exe");
  if (exe.empty() || GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES)
    return false;
  SHELLEXECUTEINFOW info{};
  info.cbSize = sizeof(info);
  info.fMask = SEE_MASK_NOCLOSEPROCESS;
  info.hwnd = owner;
  info.lpVerb = L"runas";
  info.lpFile = exe.c_str();
  info.nShow = SW_HIDE;
  if (!ShellExecuteExW(&info))
    return false;
  bool ready = false;
  const DWORD started = GetTickCount();
  // 首次冷启动 + 杀软扫描常常超过 5 秒，超时直接把刚授权成功的助手杀掉会让
  // 用户看到"已授权但没生效"。放宽到 15 秒，且杀之前再确认一次。
  while (GetTickCount() - started < 15000) {
    if (HostResponding(owner)) {
      ready = true;
      break;
    }
    if (info.hProcess && WaitForSingleObject(info.hProcess, 50) != WAIT_TIMEOUT)
      break;
    if (!info.hProcess)
      Sleep(50);
  }
  // Only terminate the exact child started by this failed explicit request.
  // 结束之前再确认一次：UAC 刚通过时助手可能刚好进入响应状态。
  if (!ready)
    ready = HostResponding(owner);
  if (info.hProcess) {
    if (!ready && WaitForSingleObject(info.hProcess, 0) == WAIT_TIMEOUT)
      TerminateProcess(info.hProcess, ERROR_TIMEOUT);
    CloseHandle(info.hProcess);
  }
  return ready;
}
inline bool StopElevatedHost(HWND owner) {
  if (!detail::OwnWindow(owner) ||
      !detail::InstalledImage(GetCurrentProcess(), L"NovaPlugins.exe"))
    return false;
  const HWND helper = detail::HelperWindow();
  if (!helper)
    return true;
  HANDLE process = detail::OpenHelper(helper);
  if (!process)
    return false;
  DWORD session = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &session);
  StopRequest stop{sizeof(StopRequest), kVersion, GetCurrentProcessId(),
                   session};
  LRESULT result = 0;
  detail::Send(helper, owner, kStopTag, &stop, sizeof(stop), 100, &result);
  // An authenticated stop is irreversible even if its reply times out.
  const DWORD start = GetTickCount();
  while (detail::Alive(process) && GetTickCount() - start < 1000)
    Sleep(10);
  const bool ok = !detail::Alive(process);
  CloseHandle(process);
  return ok;
}
class Client {
 public:
  Client() = default;
  ~Client() { Close(); }
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;
  bool Update(HWND reply,
              HWND foreground,
              bool armed,
              unsigned modifier,
              unsigned scope,
              unsigned mask) {
    if (!detail::OwnWindow(reply) || !ValidOptions(modifier, scope, mask)) {
      Close();
      return false;
    }
    if (!armed) {
      Close();
      return true;
    }
    DWORD fgpid = 0;
    if (!IsWindow(foreground) || foreground != GetForegroundWindow() ||
        !GetWindowThreadProcessId(foreground, &fgpid) ||
        fgpid != GetCurrentProcessId()) {
      Close();
      return false;
    }
    GUITHREADINFO gui{};
    gui.cbSize = sizeof(gui);
    const DWORD thread = GetWindowThreadProcessId(foreground, nullptr);
    if (!GetGUIThreadInfo(thread, &gui) || !gui.hwndFocus) {
      Close();
      return false;
    }
    if (reply_ && (reply_ != reply || foreground_ != foreground ||
                   focus_ != gui.hwndFocus || GetTickCount() - updated_ > 750))
      Close();
    if (reply_ && (modifier != modifier_ || scope != scope_ || mask != mask_))
      Close();
    if (Ready() && GetTickCount() - updated_ < 250 && modifier == modifier_ &&
        scope == scope_ && mask == mask_)
      return true;
    if (!EnsureHost())
      return false;
    Snapshot s{};
    s.size = sizeof(s);
    s.version = kVersion;
    s.pid = GetCurrentProcessId();
    if (!ProcessIdToSessionId(s.pid, &s.session)) {
      Close();
      return false;
    }
    s.reply = reinterpret_cast<uintptr_t>(reply);
    s.foreground = reinterpret_cast<uintptr_t>(foreground);
    s.foreground_pid = fgpid;
    s.token = token_;
    s.birth = detail::Birth(GetCurrentProcess());
    s.sequence = NextSequence();
    s.armed = 1;
    s.modifier = modifier;
    s.scope = scope;
    s.mask = mask;
    reply_ = reply;
    LRESULT status = 0;
    if (!detail::Send(helper_, reply_, kSnapshotTag, &s, sizeof(s), 50,
                      &status) ||
        (status != 2 && status != 3)) {
      Close();
      return false;
    }
    if (status == 3) {
      last_event_ = 0;
      edge_head_ = edge_count_ = 0;
    }
    foreground_ = foreground;
    focus_ = gui.hwndFocus;
    updated_ = GetTickCount();
    modifier_ = modifier;
    scope_ = scope;
    mask_ = mask;
    ready_ = true;
    return true;
  }
  bool Poll(HWND reply) { return reply == reply_ && Ready(); }
  bool Ready() const { return ready_ && HostAlive(); }
  bool Closed() const { return !HostAlive(); }
  void Close() {
    if (HostAlive() && reply_ && token_) {
      Snapshot s{};
      s.size = sizeof(s);
      s.version = kVersion;
      s.pid = GetCurrentProcessId();
      ProcessIdToSessionId(s.pid, &s.session);
      s.reply = reinterpret_cast<uintptr_t>(reply_);
      s.token = token_;
      s.birth = detail::Birth(GetCurrentProcess());
      s.sequence = NextSequence();
      s.modifier = kCtrl;
      detail::Send(helper_, reply_, kSnapshotTag, &s, sizeof(s), 50);
    }
    if (process_)
      CloseHandle(process_);
    helper_ = reply_ = foreground_ = focus_ = nullptr;
    process_ = nullptr;
    token_ = 0;
    updated_ = modifier_ = scope_ = mask_ = 0;
    sequence_ = last_event_ = 0;
    edge_head_ = edge_count_ = 0;
    ready_ = false;
  }
  bool HandleMessage(UINT msg, WPARAM wp, LPARAM lp, int& letter) {
    letter = -1;
    if (msg != kWakeMessage)
      return false;
    if (!Ready() || static_cast<DWORD>(lp) != WakeToken(token_))
      return true;
    const uint32_t seq = static_cast<uint32_t>(wp);
    if (!Newer(seq, last_event_))
      return true;
    PollRequest q{};
    q.size = sizeof(q);
    q.version = kVersion;
    q.pid = GetCurrentProcessId();
    q.reply = reinterpret_cast<uintptr_t>(reply_);
    q.token = token_;
    q.birth = detail::Birth(GetCurrentProcess());
    q.sequence = seq;
    LRESULT response = 0;
    if (!detail::Send(helper_, reply_, kPollTag, &q, sizeof(q), 50,
                      &response)) {
      Close();
      return true;
    }
    const DWORD value = static_cast<DWORD>(response), kind = value & 3;
    if (!value)
      return true;
    last_event_ = seq;
    if (kind == kChord && ((value >> 12) & 31) < 26)
      letter = (value >> 12) & 31;
    if (kind == kOwnedEdge && edge_count_ < edges_.size()) {
      edges_[(edge_head_ + edge_count_) % edges_.size()] = {
          (value >> 2) & 255, ((value >> 10) & 1) != 0,
          ((value >> 11) & 1) != 0};
      ++edge_count_;
    }
    return true;
  }
  // Drain only leading edges, never overtake a queued navigation chord.
  void SyncOwnedEdges() {
    for (unsigned i = 0;
         i < edges_.size() && Ready() && edge_count_ < edges_.size(); ++i) {
      PollRequest q{};
      q.size = sizeof(q);
      q.version = kVersion;
      q.pid = GetCurrentProcessId();
      q.reply = reinterpret_cast<uintptr_t>(reply_);
      q.token = token_;
      q.birth = detail::Birth(GetCurrentProcess());
      LRESULT response = 0;
      if (!detail::Send(helper_, reply_, kPollTag, &q, sizeof(q), 20,
                        &response)) {
        Close();
        return;
      }
      const DWORD value = static_cast<DWORD>(response);
      if ((value & 3) != kOwnedEdge)
        return;
      edges_[(edge_head_ + edge_count_) % edges_.size()] = {
          (value >> 2) & 255, ((value >> 10) & 1) != 0,
          ((value >> 11) & 1) != 0};
      ++edge_count_;
    }
  }
  bool TakeOwnedEdge(unsigned& vk, bool& up, bool& extended) {
    if (!edge_count_)
      return false;
    const auto& edge = edges_[edge_head_];
    vk = edge.vk;
    up = edge.up;
    extended = edge.extended;
    edge_head_ = (edge_head_ + 1) % edges_.size();
    --edge_count_;
    return true;
  }

 private:
  struct Edge {
    unsigned vk = 0;
    bool up = false, extended = false;
  };
  uint32_t NextSequence() {
    if (++sequence_ == 0)
      ++sequence_;
    return sequence_;
  }
  bool HostAlive() const {
    DWORD pid = 0;
    return detail::Alive(process_) && IsWindow(helper_) &&
           GetWindowThreadProcessId(helper_, &pid) &&
           pid == GetProcessId(process_);
  }
  bool EnsureHost() {
    if (HostAlive())
      return true;
    Close();
    helper_ = detail::HelperWindow();
    process_ = detail::OpenHelper(helper_);
    if (!process_ || !detail::Random64(token_)) {
      Close();
      return false;
    }
    return true;
  }
  HWND helper_ = nullptr, reply_ = nullptr, foreground_ = nullptr,
       focus_ = nullptr;
  DWORD updated_ = 0, modifier_ = 0, scope_ = 0, mask_ = 0;
  HANDLE process_ = nullptr;
  uint64_t token_ = 0;
  uint32_t sequence_ = 0, last_event_ = 0;
  std::array<Edge, 32> edges_{};
  unsigned edge_head_ = 0, edge_count_ = 0;
  bool ready_ = false;
};
}  // namespace keyhookhost
}  // namespace nova
