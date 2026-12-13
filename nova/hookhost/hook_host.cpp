#include <windows.h>
#include <tlhelp32.h>
#include <cwchar>
#include <cstring>
#include <cstdio>
#include <mutex>
#include <NovaKeyHookHost.h>

using namespace nova::keyhookhost;
namespace {
struct Host {
  HWND window = nullptr, reply = nullptr, foreground = nullptr, focus = nullptr;
  DWORD thread = 0, modifier = 0, scope = 0, mask = 0;
  HANDLE process = nullptr;
  HHOOK hook = nullptr;
  Lease lease;
  EventQueue queue;
  KeyState keys;
  bool provisional = false, stopping = false;
} g;
struct Transport {
  HANDLE pipe = INVALID_HANDLE_VALUE, worker = nullptr;
  HANDLE stop = nullptr, request_ready = nullptr, response_ready = nullptr;
  std::mutex lock;
  RpcRequest request{};
  DWORD actual_pid = 0;
  uint64_t actual_birth = 0;
  DWORD value = 0, arm_status = 0;
  bool pending = false, finish = false, commit = false;
} rpc;

bool SameInputDesktop() {
  HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
  if (!input)
    return false;
  wchar_t a[128]{}, b[128]{};
  DWORD n = 0;
  const bool ok =
      GetUserObjectInformationW(input, UOI_NAME, a, sizeof(a), &n) &&
      GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),
                                UOI_NAME, b, sizeof(b), &n) &&
      !_wcsicmp(a, b) && !_wcsicmp(a, L"Default");
  CloseDesktop(input);
  return ok;
}
bool FocusMatches() {
  if (GetForegroundWindow() != g.foreground || !detail::Alive(g.process))
    return false;
  DWORD pid = 0;
  if (GetWindowThreadProcessId(g.foreground, &pid) != g.thread ||
      pid != g.lease.identity.pid)
    return false;
  if (!GetWindowThreadProcessId(g.reply, &pid) || pid != g.lease.identity.pid)
    return false;
  GUITHREADINFO info{};
  info.cbSize = sizeof(info);
  return GetGUIThreadInfo(g.thread, &info) && info.hwndFocus == g.focus;
}
bool Live() {
  return g.lease.Live(GetTickCount(), FocusMatches(), detail::Alive(g.process));
}
void Clear() {
  if (g.hook)
    UnhookWindowsHookEx(g.hook);
  g.hook = nullptr;
  if (g.process)
    CloseHandle(g.process);
  g.process = nullptr;
  g.reply = g.foreground = g.focus = nullptr;
  g.thread = 0;
  g.lease.Reset();
  g.queue.Reset();
  g.keys.Reset();
  g.provisional = false;
}
void Seed() {
  g.keys.Reset();
  for (DWORD vk : {DWORD(VK_LCONTROL), DWORD(VK_RCONTROL), DWORD(VK_LMENU),
                   DWORD(VK_RMENU), DWORD(VK_LSHIFT), DWORD(VK_RSHIFT),
                   DWORD(VK_LWIN), DWORD(VK_RWIN)})
    g.keys.down[vk] = (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0;
}
bool HasNovaModule(DWORD pid, HANDLE process) {
  HANDLE snapshot =
      CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
  if (snapshot == INVALID_HANDLE_VALUE)
    return false;
  BOOL wow = FALSE;
  if (!IsWow64Process(process, &wow)) {
    CloseHandle(snapshot);
    return false;
  }
  wchar_t system[MAX_PATH]{};
  const UINT n = wow ? GetSystemWow64DirectoryW(system, _countof(system))
                     : GetSystemDirectoryW(system, _countof(system));
  const auto expected = n && n < _countof(system)
                            ? std::wstring(system) + wchar_t(92) + L"nova.dll"
                            : std::wstring();
  MODULEENTRY32W module{};
  module.dwSize = sizeof(module);
  bool found = false;
  if (!expected.empty() && Module32FirstW(snapshot, &module))
    do {
      if (!_wcsicmp(module.szModule, L"nova.dll") &&
          !_wcsicmp(module.szExePath, expected.c_str())) {
        found = true;
        break;
      }
    } while (Module32NextW(snapshot, &module));
  CloseHandle(snapshot);
  return found;
}
HANDLE Authenticate(HWND sender, const Identity& identity) {
  DWORD pid = 0;
  if (!IsWindow(sender) || !GetWindowThreadProcessId(sender, &pid) ||
      pid != identity.pid ||
      reinterpret_cast<uintptr_t>(sender) != identity.reply ||
      !detail::SameSession(pid))
    return nullptr;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (process && detail::Alive(process) &&
      detail::Birth(process) == identity.birth && detail::SameUser(process) &&
      HasNovaModule(pid, process))
    return process;
  if (process)
    CloseHandle(process);
  return nullptr;
}
bool SenderBound(HWND sender, const Identity& id) {
  DWORD pid = 0;
  return id == g.lease.identity && sender == g.reply && IsWindow(sender) &&
         GetWindowThreadProcessId(sender, &pid) && pid == id.pid &&
         detail::Alive(g.process);
}
bool Queue(EventKind kind, DWORD vk, bool up, bool extended) {
  uint32_t seq = 0;
  if (!g.queue.Push(PackEvent(kind, vk, up, extended), seq))
    return false;
  return PostMessageW(g.reply, kWakeMessage, seq,
                      WakeToken(g.lease.identity.token)) != FALSE;
}
LRESULT CALLBACK Hook(int code, WPARAM message, LPARAM data) {
  if (code < 0 || (message != WM_KEYDOWN && message != WM_SYSKEYDOWN &&
                   message != WM_KEYUP && message != WM_SYSKEYUP))
    return CallNextHookEx(g.hook, code, message, data);
  const auto& key = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
  if (key.flags & (LLKHF_INJECTED | LLKHF_LOWER_IL_INJECTED))
    return CallNextHookEx(g.hook, code, message, data);
  if (g.provisional)
    return CallNextHookEx(g.hook, code, message, data);
  if (!Live()) {
    Clear();
    return CallNextHookEx(nullptr, code, message, data);
  }
  KeyEvent event{key.vkCode, key.scanCode, (key.flags & LLKHF_EXTENDED) != 0,
                 message == WM_KEYUP || message == WM_SYSKEYUP, false};
  const KeyState before = g.keys;
  const Decision decision =
      g.keys.Process(event, g.modifier, g.scope, g.mask, true,
                     g.queue.count < g.queue.entries.size());
  if (decision.event != kNoEvent &&
      !Queue(decision.event, CanonicalKey(event.vk, event.extended, event.scan),
             event.up, event.extended)) {
    g.keys = before;
    Clear();
    return CallNextHookEx(nullptr, code, message, data);
  }
  if (!decision.swallow)
    return CallNextHookEx(g.hook, code, message, data);
  // Reinstall on a modifier edge only; the pure ownership state remains intact.
  if (decision.event == kOwnedEdge && !event.up && g.hook) {
    UnhookWindowsHookEx(g.hook);
    g.hook =
        SetWindowsHookExW(WH_KEYBOARD_LL, Hook, GetModuleHandleW(nullptr), 0);
    if (!g.hook) {
      Clear();
      return CallNextHookEx(nullptr, code, message, data);
    }
  }
  return 1;
}
LRESULT OnSnapshot(HWND sender, const COPYDATASTRUCT& cds) {
  if (g.stopping)
    return 0;
  if (cds.cbData != sizeof(Snapshot) || !cds.lpData)
    return 0;
  Snapshot s{};
  memcpy(&s, cds.lpData, sizeof(s));
  if (s.size != sizeof(s) || s.version != kVersion || s.armed > 1 ||
      !ValidOptions(s.modifier, s.scope, s.mask) ||
      (s.armed && s.scope == kScopeMatched && !s.mask))
    return 0;
  Identity id{s.pid, s.reply, s.token, s.birth};
  if (s.reply != static_cast<uint64_t>(reinterpret_cast<uintptr_t>(sender)))
    return 0;
  DWORD session = 0;
  if (!ProcessIdToSessionId(s.pid, &session) || session != s.session ||
      !detail::SameSession(s.pid))
    return 0;
  const bool same = SenderBound(sender, id);
  if (!s.armed) {
    if (!same || !Newer(s.sequence, g.lease.sequence))
      return 0;
    Clear();
    return 1;
  }
  const HWND foreground =
      reinterpret_cast<HWND>(static_cast<uintptr_t>(s.foreground));
  DWORD actual_pid = 0, reply_pid = 0;
  const DWORD thread = GetWindowThreadProcessId(foreground, &actual_pid);
  const DWORD reply_thread = GetWindowThreadProcessId(sender, &reply_pid);
  GUITHREADINFO gui{};
  gui.cbSize = sizeof(gui);
  if (!thread || thread != reply_thread || actual_pid != s.pid ||
      reply_pid != s.pid || s.foreground_pid != actual_pid ||
      foreground != GetForegroundWindow() || !GetGUIThreadInfo(thread, &gui) ||
      !gui.hwndFocus || !SameInputDesktop())
    return 0;
  if (!same && Live())
    return 0;
  const bool new_context = !same || !Live() || g.foreground != foreground ||
                           g.focus != gui.hwndFocus ||
                           g.modifier != s.modifier || g.scope != s.scope ||
                           g.mask != s.mask;
  if (new_context) {
    HANDLE process = Authenticate(sender, id);
    if (!process)
      return 0;
    Clear();
    g.process = process;
    g.reply = sender;
    g.foreground = foreground;
    g.focus = gui.hwndFocus;
    g.thread = thread;
    g.queue.Reset(id);
    Seed();
  }
  const DWORD previous_updated = g.lease.updated;
  if (!g.lease.Accept(id, s.sequence, GetTickCount(), true, false))
    return 0;
  if (!new_context)
    g.lease.updated = previous_updated;  // Heartbeat is not renewed until ACK.
  g.modifier = s.modifier;
  g.scope = s.scope;
  g.mask = s.mask;
  if (!g.hook)
    g.hook =
        SetWindowsHookExW(WH_KEYBOARD_LL, Hook, GetModuleHandleW(nullptr), 0);
  if (!g.hook) {
    Clear();
    return 0;
  }
  return new_context ? 3 : 2;
}
LRESULT OnPoll(HWND sender, const COPYDATASTRUCT& cds) {
  if (cds.cbData != sizeof(PollRequest) || !cds.lpData)
    return 0;
  PollRequest q{};
  memcpy(&q, cds.lpData, sizeof(q));
  const Identity id{q.pid, q.reply, q.token, q.birth};
  if (q.size != sizeof(q) || q.version != kVersion || q.reserved ||
      !SenderBound(sender, id))
    return 0;
  if (!Live()) {
    Clear();
    return 0;
  }
  return g.queue.Pop(id, q.sequence);
}
LRESULT OnStop(HWND sender, const COPYDATASTRUCT& cds) {
  if (cds.cbData != sizeof(StopRequest) || !cds.lpData)
    return 0;
  StopRequest s{};
  memcpy(&s, cds.lpData, sizeof(s));
  DWORD pid = 0, session = 0;
  if (s.size != sizeof(s) || s.version != kVersion || !IsWindow(sender) ||
      !GetWindowThreadProcessId(sender, &pid) || pid != s.pid ||
      !ProcessIdToSessionId(pid, &session) || session != s.session ||
      !detail::SameSession(pid))
    return 0;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  const bool valid = process && detail::Alive(process) &&
                     detail::SameUser(process) &&
                     detail::InstalledImage(process, L"NovaPlugins.exe");
  if (process)
    CloseHandle(process);
  if (!valid)
    return 0;
  g.stopping = true;
  Clear();
  return 1;
}
void CALLBACK
DesktopChanged(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
  Clear();
}
LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
  if (message == WM_COPYDATA)
    return 0;  // Sender HWND is not caller authentication.
  if (message == WM_TIMER && wp == kTimerId) {
    if (g.lease.armed && (!Live() || !SameInputDesktop()))
      Clear();
    if (g.queue.count) {
      const auto& first = g.queue.entries[g.queue.head];
      PostMessageW(g.reply, kWakeMessage, first.sequence,
                   WakeToken(g.lease.identity.token));
    }
    return 0;
  }
  if (message == WM_QUERYENDSESSION) {
    Clear();
    return TRUE;
  }
  if (message == WM_CLOSE || (message == WM_ENDSESSION && wp)) {
    Clear();
    if (rpc.stop)
      SetEvent(rpc.stop);
    PostQuitMessage(0);
    return 0;
  }
  if (message == WM_DESTROY) {
    Clear();
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(window, message, wp, lp);
}
void ServiceRequest() {
  std::lock_guard<std::mutex> guard(rpc.lock);
  ResetEvent(rpc.request_ready);
  if (!rpc.pending)
    return;
  const auto& request = rpc.request;
  rpc.value = 0;
  if (rpc.finish) {
    Snapshot s{};
    memcpy(&s, request.payload, sizeof(s));
    if (g.lease.identity == Identity{s.pid, s.reply, s.token, s.birth} &&
        g.lease.sequence == s.sequence) {
      if (rpc.commit && request.deadline > GetTickCount64() && Live()) {
        if (g.provisional)
          Seed();  // Keys pressed during a new provisional lease were not
                   // captured.
        g.provisional = false;
        g.lease.updated = GetTickCount();
        rpc.value = rpc.arm_status;
      } else
        Clear();
    }
    rpc.finish = false;
    rpc.pending = false;
    SetEvent(rpc.response_ready);
    return;
  }
  if (ValidRpc(request, rpc.actual_pid) &&
      request.deadline > GetTickCount64() &&
      request.deadline - GetTickCount64() <= 200) {
    COPYDATASTRUCT data{};
    data.dwData = request.tag;
    data.cbData = request.bytes;
    data.lpData = const_cast<BYTE*>(request.payload);
    const HWND sender =
        reinterpret_cast<HWND>(static_cast<uintptr_t>(request.sender));
    uint64_t claimed_birth = rpc.actual_birth;
    if (request.tag == kSnapshotTag) {
      Snapshot s{};
      memcpy(&s, request.payload, sizeof(s));
      claimed_birth = s.birth;
    }
    if (request.tag == kPollTag) {
      PollRequest q{};
      memcpy(&q, request.payload, sizeof(q));
      claimed_birth = q.birth;
    }
    if (claimed_birth == rpc.actual_birth) {
      if (request.tag == kSnapshotTag)
        rpc.value = static_cast<DWORD>(OnSnapshot(sender, data));
      if (request.tag == kPollTag)
        rpc.value = static_cast<DWORD>(OnPoll(sender, data));
      if (request.tag == kStopTag)
        rpc.value = static_cast<DWORD>(OnStop(sender, data));
      if (request.tag == kPingTag && !g.stopping)
        rpc.value = 1;
      if (request.tag == kSnapshotTag && rpc.value == 3)
        g.provisional = true;
      if (request.tag == kSnapshotTag && request.deadline <= GetTickCount64()) {
        Snapshot s{};
        memcpy(&s, request.payload, sizeof(s));
        if (g.lease.identity == Identity{s.pid, s.reply, s.token, s.birth})
          Clear();
        rpc.value = 0;
      }
    }
  }
  rpc.pending = false;
  SetEvent(rpc.response_ready);
}
DWORD WINAPI PipeWorker(void*) {
  while (WaitForSingleObject(rpc.stop, 0) == WAIT_TIMEOUT) {
    OVERLAPPED connect{};
    connect.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!connect.hEvent)
      break;
    BOOL connected = ConnectNamedPipe(rpc.pipe, &connect);
    DWORD error = connected ? ERROR_SUCCESS : GetLastError();
    if (!connected && error == ERROR_IO_PENDING) {
      HANDLE waits[] = {connect.hEvent, rpc.stop};
      const DWORD wait = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
      DWORD ignored = 0;
      if (wait == WAIT_OBJECT_0)
        connected = GetOverlappedResult(rpc.pipe, &connect, &ignored, FALSE);
      else {
        CancelIoEx(rpc.pipe, &connect);
        GetOverlappedResult(rpc.pipe, &connect, &ignored, TRUE);
      }
    } else if (error == ERROR_PIPE_CONNECTED)
      connected = TRUE;
    CloseHandle(connect.hEvent);
    if (!connected) {
      DisconnectNamedPipe(rpc.pipe);
      continue;
    }
    RpcRequest request{};
    DWORD pid = 0;
    HANDLE caller = nullptr;
    bool authenticated =
        GetNamedPipeClientProcessId(rpc.pipe, &pid) && detail::SameSession(pid);
    if (authenticated)
      caller = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    authenticated = authenticated && caller && detail::Alive(caller) &&
                    detail::SameUser(caller);
    const uint64_t birth = authenticated ? detail::Birth(caller) : 0;
    bool ok = authenticated && birth &&
              detail::Transfer(rpc.pipe, false, &request, sizeof(request), 200,
                               rpc.stop);
    DWORD value = 0;
    if (ok && ValidRpc(request, pid) && detail::Alive(caller)) {
      {
        std::lock_guard<std::mutex> guard(rpc.lock);
        rpc.request = request;
        rpc.actual_pid = pid;
        rpc.actual_birth = birth;
        rpc.value = 0;
        rpc.finish = false;
        rpc.pending = true;
        ResetEvent(rpc.response_ready);
        SetEvent(rpc.request_ready);
      }
      HANDLE waits[] = {rpc.response_ready, rpc.stop};
      ok = WaitForMultipleObjects(2, waits, FALSE, 200) == WAIT_OBJECT_0;
      {
        std::lock_guard<std::mutex> guard(rpc.lock);
        value = rpc.value;  // Also cancel a request serviced just as the wait
                            // timed out.
        rpc.pending = false;
        ResetEvent(rpc.request_ready);
      }
    }
    const bool stop_accepted = request.tag == kStopTag && value == 1;
    if (ok) {
      RpcResponse response{kRpcMagic, kVersion, request.nonce, value, 0};
      ok = detail::Transfer(rpc.pipe, true, &response, sizeof(response), 200,
                            rpc.stop);
    }
    if (ok) {
      RpcResponse acknowledgment{};
      ok = detail::Transfer(rpc.pipe, false, &acknowledgment,
                            sizeof(acknowledgment), 200, rpc.stop) &&
           acknowledgment.magic == kRpcMagic &&
           acknowledgment.version == kVersion &&
           acknowledgment.nonce == request.nonce &&
           acknowledgment.value == value && !acknowledgment.reserved;
    }
    if (request.tag == kSnapshotTag && (value == 2 || value == 3)) {
      {
        std::lock_guard<std::mutex> guard(rpc.lock);
        rpc.request = request;
        rpc.finish = true;
        rpc.commit = ok;
        rpc.arm_status = value;
        rpc.pending = true;
        ResetEvent(rpc.response_ready);
        SetEvent(rpc.request_ready);
      }
      HANDLE waits[] = {rpc.response_ready, rpc.stop};
      if (WaitForMultipleObjects(2, waits, FALSE, 200) != WAIT_OBJECT_0) {
        if (caller)
          CloseHandle(caller);
        DisconnectNamedPipe(rpc.pipe);
        PostMessageW(g.window, WM_CLOSE, 0, 0);
        break;  // Never overwrite an unserviced commit/cancel request.
      }
    }
    if (request.tag == kSnapshotTag && (value == 2 || value == 3)) {
      std::lock_guard<std::mutex> guard(rpc.lock);
      value = rpc.value;
    }
    if (ok) {
      RpcResponse committed{kRpcMagic, kVersion, request.nonce, value, 0};
      ok = detail::Transfer(rpc.pipe, true, &committed, sizeof(committed), 200,
                            rpc.stop);
      RpcResponse receipt{};
      ok = ok &&
           detail::Transfer(rpc.pipe, false, &receipt, sizeof(receipt), 200,
                            rpc.stop) &&
           receipt.magic == kRpcMagic && receipt.version == kVersion &&
           receipt.nonce == request.nonce && receipt.value == value &&
           !receipt.reserved;
    }
    if (!ok && request.tag == kSnapshotTag && (value == 2 || value == 3)) {
      // A failed final reply must revoke only this exact lease, never its
      // successor.
      {
        std::lock_guard<std::mutex> guard(rpc.lock);
        rpc.request = request;
        rpc.finish = true;
        rpc.commit = false;
        rpc.pending = true;
        ResetEvent(rpc.response_ready);
        SetEvent(rpc.request_ready);
      }
      HANDLE waits[] = {rpc.response_ready, rpc.stop};
      if (WaitForMultipleObjects(2, waits, FALSE, 200) != WAIT_OBJECT_0) {
        if (caller)
          CloseHandle(caller);
        DisconnectNamedPipe(rpc.pipe);
        PostMessageW(g.window, WM_CLOSE, 0, 0);
        break;
      }
    }
    if (caller)
      CloseHandle(caller);
    DisconnectNamedPipe(rpc.pipe);
    if (stop_accepted) {
      PostMessageW(g.window, WM_CLOSE, 0, 0);
      break;
    }
  }
  return 0;
}
void StopTransport() {
  if (rpc.stop)
    SetEvent(rpc.stop);
  if (rpc.pipe != INVALID_HANDLE_VALUE)
    CancelIoEx(rpc.pipe, nullptr);
  if (rpc.worker) {
    WaitForSingleObject(rpc.worker, INFINITE);
    CloseHandle(rpc.worker);
    rpc.worker = nullptr;
  }
  if (rpc.pipe != INVALID_HANDLE_VALUE) {
    CloseHandle(rpc.pipe);
    rpc.pipe = INVALID_HANDLE_VALUE;
  }
  for (HANDLE* handle : {&rpc.stop, &rpc.request_ready, &rpc.response_ready}) {
    if (*handle)
      CloseHandle(*handle);
    *handle = nullptr;
  }
}
bool StartTransport() {
  auto user = detail::User(GetCurrentProcess());
  if (user.empty())
    return false;
  LPWSTR sid = nullptr;
  if (!ConvertSidToStringSidW(
          reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid, &sid))
    return false;
  // Read/write data only: clients cannot create another pipe instance.
  const std::wstring sddl = std::wstring(L"D:P(A;;GA;;;SY)(A;;0x0012019b;;;") +
                            sid + L")S:(ML;;NW;;;ME)";
  LocalFree(sid);
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
          sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
    return false;
  SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
  const auto name = detail::PipeName(GetCurrentProcessId());
  rpc.pipe = CreateNamedPipeW(
      name.c_str(),
      PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
      PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT |
          PIPE_REJECT_REMOTE_CLIENTS,
      1, sizeof(RpcResponse), sizeof(RpcRequest), 0, &security);
  LocalFree(descriptor);
  if (rpc.pipe == INVALID_HANDLE_VALUE)
    return false;
  rpc.stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  rpc.request_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  rpc.response_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!rpc.stop || !rpc.request_ready || !rpc.response_ready) {
    StopTransport();
    return false;
  }
  rpc.worker = CreateThread(nullptr, 0, PipeWorker, nullptr, 0, nullptr);
  if (!rpc.worker) {
    StopTransport();
    return false;
  }
  return true;
}
// Allow only same-user TOKEN_QUERY on this token; medium clients must verify
// SID/elevation.
bool AllowTokenQuery() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(),
                        TOKEN_QUERY | READ_CONTROL | WRITE_DAC, &token))
    return false;
  auto user = detail::User(GetCurrentProcess());
  PACL old_acl = nullptr, acl = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  DWORD status =
      GetSecurityInfo(token, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION,
                      nullptr, nullptr, &old_acl, nullptr, &descriptor);
  if (status == ERROR_SUCCESS && !user.empty()) {
    EXPLICIT_ACCESSW access{};
    access.grfAccessPermissions = TOKEN_QUERY;
    access.grfAccessMode = GRANT_ACCESS;
    access.grfInheritance = NO_INHERITANCE;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access.Trustee.TrusteeType = TRUSTEE_IS_USER;
    access.Trustee.ptstrName = reinterpret_cast<LPWSTR>(
        reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid);
    status = SetEntriesInAclW(1, &access, old_acl, &acl);
    if (status == ERROR_SUCCESS)
      status =
          SetSecurityInfo(token, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION,
                          nullptr, nullptr, acl, nullptr);
  } else
    status = ERROR_ACCESS_DENIED;
  if (acl)
    LocalFree(acl);
  if (descriptor)
    LocalFree(descriptor);
  CloseHandle(token);
  return status == ERROR_SUCCESS;
}
}  // namespace
int wmain(int argc, wchar_t** argv) {
  if (argc == 2 && !wcscmp(argv[1], L"--self-test"))
    return RunSelfTest();
  if (argc != 1 || !SameInputDesktop() ||
      !detail::Elevated(GetCurrentProcess()) ||
      !detail::InstalledImage(GetCurrentProcess(), L"NovaKeyHookHost.exe") ||
      !AllowTokenQuery())
    return 2;
  if (HWND window = detail::HelperWindow()) {
    HANDLE process = detail::OpenHelper(window);
    if (process) {
      CloseHandle(process);
      return 0;
    }
  }
  WNDCLASSW wc{};
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kWindowClass;
  if (!RegisterClassW(&wc))
    return 3;
  g.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kWindowClass,
                             L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                             wc.hInstance, nullptr);
  if (!g.window)
    return 4;
  if (!SetTimer(g.window, kTimerId, 100, nullptr) || !StartTransport()) {
    DestroyWindow(g.window);
    return 5;
  }
  HWINEVENTHOOK desktop =
      SetWinEventHook(EVENT_SYSTEM_DESKTOPSWITCH, EVENT_SYSTEM_DESKTOPSWITCH,
                      nullptr, DesktopChanged, 0, 0, WINEVENT_OUTOFCONTEXT);
  if (!desktop) {
    StopTransport();
    DestroyWindow(g.window);
    return 6;
  }
  MSG message{};
  bool running = true;
  while (running) {
    const DWORD result = MsgWaitForMultipleObjects(1, &rpc.request_ready, FALSE,
                                                   INFINITE, QS_ALLINPUT);
    if (result == WAIT_OBJECT_0)
      ServiceRequest();
    else if (result != WAIT_OBJECT_0 + 1)
      break;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      if (message.message == WM_QUIT) {
        running = false;
        break;
      }
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }
  StopTransport();
  UnhookWinEvent(desktop);
  Clear();
  if (IsWindow(g.window))
    DestroyWindow(g.window);
  return 0;
}
