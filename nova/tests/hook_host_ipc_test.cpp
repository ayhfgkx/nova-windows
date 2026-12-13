// Hosted-runner IPC smoke: no synthetic or physical key generation.
#include <windows.h>
#include <NovaKeyHookHost.h>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <stdexcept>
#include <string>

namespace kh = nova::keyhookhost;
namespace {
unsigned checks = 0, rejection_checks = 0, lifecycle_checks = 0;
const char* medium_source = "unavailable";
const char* spawn_api = "unavailable", *required_privilege = "unavailable";
DWORD spawn_error = ERROR_SUCCESS, privilege_enable_error = ERROR_SUCCESS, failed_error = ERROR_SUCCESS;
bool privilege_enabled = false;
bool medium_verified = false;
DWORD medium_exit = STILL_ACTIVE;
bool victim_finish = false;
constexpr UINT kVictimFinish = WM_APP + 0x7f;
const char* failed_check = "none";
void Check(bool ok, const char* label, bool lifecycle = false, DWORD error = ERROR_SUCCESS) {
  failed_check = label;
  if (!ok) { failed_error = error ? error : GetLastError(); throw std::runtime_error(label); }
  ++checks;
  if (lifecycle) ++lifecycle_checks;
}
void Reject(bool ok, const char* label) { Check(ok, label); ++rejection_checks; }
bool HostedRunner() {
  wchar_t a[32]{}, b[32]{};
  return GetEnvironmentVariableW(L"GITHUB_ACTIONS", a, 32) && !wcscmp(a, L"true") &&
      GetEnvironmentVariableW(L"RUNNER_ENVIRONMENT", b, 32) && !wcscmp(b, L"github-hosted");
}
bool Hosted() {
  return HostedRunner() && kh::detail::Elevated(GetCurrentProcess());
}
bool DefaultDesktop() {
  wchar_t name[128]{};
  DWORD size = 0;
  return GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, name,
                                   sizeof(name), &size) && !_wcsicmp(name, L"Default");
}
void Pump(DWORD duration) {
  const ULONGLONG end = GetTickCount64() + duration;
  do {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message); DispatchMessageW(&message);
    }
    if (GetTickCount64() >= end) break;
    MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
  } while (true);
}
LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
  // No events are manufactured. Unexpected physical wakes are never dispatched as chords.
  if (message == kh::kWakeMessage) return 0;
  if (message == kVictimFinish) { victim_finish = true; return 0; }
  return DefWindowProcW(window, message, wp, lp);
}
struct Windows {
  HWND main = nullptr, edit = nullptr, other = nullptr, reply = nullptr;
  Windows() {
    WNDCLASSW wc{}; wc.lpfnWndProc = WindowProc; wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"NovaHookIpcSmokeFixture";
    Check(RegisterClassW(&wc) != 0, "register_fixture_class");
    main = CreateWindowExW(0, wc.lpszClassName, L"Nova hosted IPC smoke (no keys)",
        WS_OVERLAPPEDWINDOW, 20, 20, 500, 160, nullptr, nullptr, wc.hInstance, nullptr);
    Check(main != nullptr, "create_foreground_window");
    edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER,
        10, 10, 450, 24, main, nullptr, wc.hInstance, nullptr);
    other = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER,
        10, 45, 450, 24, main, nullptr, wc.hInstance, nullptr);
    reply = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0,
        HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    Check(edit && other && reply, "create_same_thread_edit_reply");
    ShowWindow(main, SW_SHOW); UpdateWindow(main);
  }
  void Focus(HWND control) {
    SetForegroundWindow(main); SetActiveWindow(main); SetFocus(control); Pump(100);
    GUITHREADINFO info{}; info.cbSize = sizeof(info);
    Check(GetForegroundWindow() == main && GetGUIThreadInfo(GetCurrentThreadId(), &info) &&
          info.hwndFocus == control, "interactive_foreground_and_focus_required", true);
  }
  ~Windows() { if (reply) DestroyWindow(reply); if (main) DestroyWindow(main); }
};
LRESULT Send(HWND helper, HWND sender, DWORD tag, const void* payload, DWORD size) {
  LRESULT response = -1;
  Check(kh::detail::Send(helper, sender, tag, payload, size, 1000, &response), "authenticated_rpc_transport");
  return response;
}
kh::Snapshot Snapshot(const Windows& windows, uint64_t token, uint32_t sequence) {
  kh::Snapshot value{}; value.size = sizeof(value); value.version = kh::kVersion;
  value.pid = GetCurrentProcessId(); ProcessIdToSessionId(value.pid, &value.session);
  value.reply = reinterpret_cast<uintptr_t>(windows.reply);
  value.foreground = reinterpret_cast<uintptr_t>(windows.main);
  value.foreground_pid = value.pid; value.token = token;
  value.birth = kh::detail::Birth(GetCurrentProcess()); value.sequence = sequence;
  value.armed = 1; value.modifier = kh::kCtrl; value.scope = kh::kScopeMatched;
  value.mask = 1;  // One target permits a real lease; the test never generates keys.
  return value;
}
HMODULE LoadSystemNova(const wchar_t* root) {
  BOOL wow = FALSE; Check(IsWow64Process(GetCurrentProcess(), &wow) != FALSE, "detect_caller_bitness");
  wchar_t system[MAX_PATH]{};
  Check((wow ? GetSystemWow64DirectoryW(system, MAX_PATH) : GetSystemDirectoryW(system, MAX_PATH)) != 0,
        "resolve_system_directory");
  const auto directory = AddDllDirectory(root);
  Check(directory != nullptr, "add_installed_dependency_directory");
  const auto path = std::wstring(system) + wchar_t(92) + L"nova.dll";
  HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
      LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS);
  const DWORD load_error = module ? ERROR_SUCCESS : GetLastError();
  RemoveDllDirectory(directory); Check(module != nullptr, "load_system_nova_dll_without_registration", false, load_error);
  return module;
}
int Victim(const wchar_t* root) {
  Windows windows; windows.Focus(windows.edit); LoadSystemNova(root);
  uint64_t token = 0; Check(kh::detail::Random64(token), "victim_nonce");
  auto value = Snapshot(windows, token, 10);
  Check(Send(kh::detail::HelperWindow(), windows.reply, kh::kSnapshotTag, &value, sizeof(value)) == 3,
        "victim_validated_arm");
  DWORD written = 0;
  Check(WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), &value, sizeof(value), &written, nullptr) &&
        written == sizeof(value), "publish_victim_identity");
  const ULONGLONG deadline = GetTickCount64() + 15000;
  while (!victim_finish && GetTickCount64() < deadline) {
    Pump(100);
    if (victim_finish) break;
    ++value.sequence;
    Check(Send(kh::detail::HelperWindow(), windows.reply, kh::kSnapshotTag, &value, sizeof(value)) == 2,
          "victim_same_epoch_heartbeat");
  }
  Check(victim_finish, "victim_completion_requested");
  value.armed = 0; ++value.sequence;
  const DWORD response = static_cast<DWORD>(Send(kh::detail::HelperWindow(), windows.reply,
      kh::kSnapshotTag, &value, sizeof(value)));
  written = 0;
  Check(WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), &response, sizeof(response), &written, nullptr) &&
        written == sizeof(response), "victim_disarm_confirmation");
  return response == 1 ? 0 : 4;
}
int MediumIdentity() {
  if (!HostedRunner()) return 36;
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 31;
  DWORD bytes = 0; GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &bytes);
  std::vector<BYTE> buffer(bytes);
  const bool read = bytes && GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), bytes, &bytes);
  DWORD level = 0;
  if (read) { auto sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer.data())->Label.Sid;
    level = *GetSidSubAuthority(sid, static_cast<DWORD>(*GetSidSubAuthorityCount(sid) - 1)); }
  TOKEN_ELEVATION elevation{}; DWORD elevation_bytes = 0;
  const bool elevation_read = GetTokenInformation(token, TokenElevation, &elevation,
      sizeof(elevation), &elevation_bytes) != FALSE;
  CloseHandle(token);
  if (!read) return 44;
  if (level < SECURITY_MANDATORY_MEDIUM_RID || level >= SECURITY_MANDATORY_HIGH_RID) return 45;
  if (!elevation_read) return 48;
  if (elevation.TokenIsElevated) return 32;
  // Delay-load USER32 so initialization failures have a child-side Win32 error.
  if (!LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
    return static_cast<int>(0x10000u + GetLastError());
  if (!DefaultDesktop()) return 47;
  return 0;
}
int MediumProbe(DWORD expected_pid) {
  const int identity = MediumIdentity();
  if (identity) return identity;
  if (!expected_pid) return 34;
  const HWND helper = kh::detail::HelperWindow();
  HANDLE process = kh::detail::OpenHelper(helper);
  if (!process) {
    // Diagnose the existing production check only on failure. Never use this handle for RPC.
    DWORD pid = 0;
    if (!helper || !GetWindowThreadProcessId(helper, &pid)) return 37;
    if (pid != expected_pid || !kh::detail::SameSession(pid)) return 38;
    HANDLE query = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!query) return 39;
    int reason = 33;
    if (!kh::detail::Alive(query)) reason = 40;
    else if (!kh::detail::InstalledImage(query, L"NovaKeyHookHost.exe")) reason = 41;
    else if (!kh::detail::SameUser(query)) reason = 42;
    else if (!kh::detail::Elevated(query)) reason = 43;
    CloseHandle(query);
    return reason;
  }
  const bool expected = GetProcessId(process) == expected_pid;
  CloseHandle(process); if (!expected) return 34;
  // Unknown request cannot arm or stop; actual pipe caller is the medium process.
  const DWORD malformed = 0; LRESULT result = -1;
  if (!kh::detail::Send(helper, nullptr, 0, &malformed, sizeof(malformed), 1000, &result)) return 46;
  return result == 0 ? 0 : 35;
}
void ProbeMedium(DWORD helper_pid) {
  struct Handles { HANDLE current = nullptr, low = nullptr, process = nullptr, thread = nullptr;
    LPWCH environment = nullptr;
    ~Handles() { if (process) { if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
          TerminateProcess(process, ERROR_CANCELLED);
        WaitForSingleObject(process, 2000); CloseHandle(process); }
      if (thread) CloseHandle(thread); if (low) CloseHandle(low); if (current) CloseHandle(current);
      if (environment) FreeEnvironmentStringsW(environment); }
  } handles;
  // The restricted token inherits the access rights of our own token handle.
  Check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ADJUST_PRIVILEGES |
        TOKEN_ADJUST_DEFAULT | TOKEN_ASSIGN_PRIMARY, &handles.current) != FALSE,
        "open_admin_token_for_medium_probe");
  TOKEN_LINKED_TOKEN linked{}; DWORD bytes = 0;
  if (GetTokenInformation(handles.current, TokenLinkedToken, &linked, sizeof(linked), &bytes)) {
    TOKEN_ELEVATION_TYPE type{};
    if (GetTokenInformation(linked.LinkedToken, TokenElevationType, &type, sizeof(type), &bytes) &&
        type == TokenElevationTypeLimited) {
      Check(DuplicateTokenEx(linked.LinkedToken, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation,
            TokenPrimary, &handles.low) != FALSE, "duplicate_uac_limited_primary_token");
      medium_source = "uac-limited";
    }
    CloseHandle(linked.LinkedToken);
  }
  const bool restricted_primary = !handles.low;
  if (restricted_primary) {
    BYTE admin[SECURITY_MAX_SID_SIZE]{}; DWORD size = sizeof(admin);
    Check(CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admin, &size) != FALSE,
          "restricted_medium_admin_sid");
    SID_AND_ATTRIBUTES disabled{admin, 0};
    // Hosted runners without a linked UAC token need a filtered standard-user token.
    Check(CreateRestrictedToken(handles.current, LUA_TOKEN | DISABLE_MAX_PRIVILEGE, 1, &disabled, 0, nullptr,
          0, nullptr, &handles.low) != FALSE, "create_restricted_medium_token");
    SID_IDENTIFIER_AUTHORITY authority = SECURITY_MANDATORY_LABEL_AUTHORITY; PSID sid = nullptr;
    Check(AllocateAndInitializeSid(&authority, 1, SECURITY_MANDATORY_MEDIUM_RID, 0, 0, 0, 0, 0, 0, 0,
          &sid) != FALSE, "allocate_medium_integrity_sid");
    TOKEN_MANDATORY_LABEL label{}; label.Label.Attributes = SE_GROUP_INTEGRITY; label.Label.Sid = sid;
    const bool set = SetTokenInformation(handles.low, TokenIntegrityLevel, &label,
        static_cast<DWORD>(sizeof(label) + GetLengthSid(sid))) != FALSE;
    const DWORD set_error = set ? ERROR_SUCCESS : GetLastError();
    FreeSid(sid); Check(set, "set_real_medium_integrity", false, set_error); medium_source = "restricted-medium";
  }
  TOKEN_ELEVATION filtered{};
  Check(GetTokenInformation(handles.low, TokenElevation, &filtered, sizeof(filtered), &bytes) != FALSE,
        "query_medium_primary_elevation");
  Check(!filtered.TokenIsElevated, "medium_primary_not_elevated");
  // AsUser accepts a restricted version of the caller's own primary token.
  spawn_api = restricted_primary ? "CreateProcessAsUserW" : "CreateProcessWithTokenW";
  required_privilege = restricted_primary ? "SeIncreaseQuotaPrivilege" : "SeImpersonatePrivilege";
  TOKEN_PRIVILEGES privileges{}; privileges.PrivilegeCount = 1;
  Check(LookupPrivilegeValueW(nullptr, restricted_primary ? L"SeIncreaseQuotaPrivilege" : L"SeImpersonatePrivilege",
        &privileges.Privileges[0].Luid) != FALSE, "resolve_medium_spawn_privilege");
  privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  SetLastError(ERROR_SUCCESS);
  const BOOL adjusted = AdjustTokenPrivileges(handles.current, FALSE, &privileges, sizeof(privileges), nullptr, nullptr);
  privilege_enable_error = GetLastError();
  privilege_enabled = adjusted != FALSE && privilege_enable_error != ERROR_NOT_ALL_ASSIGNED;
  Check(privilege_enabled, "enable_medium_spawn_privilege", false, privilege_enable_error);
  wchar_t self[MAX_PATH]{}; Check(GetModuleFileNameW(nullptr, self, MAX_PATH) != 0, "medium_fixture_path");
  std::wstring command = L"\"" + std::wstring(self) + L"\" ";
  command += helper_pid ? L"--medium-probe " + std::to_wstring(helper_pid) : L"--medium-startup-child";
  STARTUPINFOW startup{}; startup.cb = sizeof(startup); PROCESS_INFORMATION child{};
  // The hosted runner already shares the installed helper's desktop. Do not
  // force a new connection to a different window station by name.
  Check(DefaultDesktop(), "medium_parent_on_default_desktop");
  if (!helper_pid) {
    wchar_t station[128]{}; DWORD size = 0;
    Check(GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, station,
                                   sizeof(station), &size) != FALSE, "parent_window_station");
    std::fprintf(stderr, "Medium startup station=%ls desktop=Default\n", station);
  }
  startup.lpDesktop = nullptr;
  handles.environment = GetEnvironmentStringsW();
  Check(handles.environment != nullptr, "inherit_medium_probe_environment");
  // A console-subsystem child started with CREATE_NO_WINDOW or
  // CREATE_NEW_CONSOLE makes the kernel start conhost.exe for the child.
  // Under the restricted medium token that conhost cannot initialise, so
  // the child dies during DLL initialization with STATUS_DLL_INIT_FAILED
  // (0xC0000142) before it runs any of its own code. Starting the child
  // without a console allocation keeps the medium identity check, the
  // helper identity check and the read-only RPC intact.
  const DWORD flags = DETACHED_PROCESS | CREATE_UNICODE_ENVIRONMENT;
  const BOOL spawned = restricted_primary
      ? CreateProcessAsUserW(handles.low, self, &command[0], nullptr, nullptr, FALSE, flags,
            handles.environment, nullptr, &startup, &child)
      : CreateProcessWithTokenW(handles.low, 0, self, &command[0], flags, handles.environment,
            nullptr, &startup, &child);
  spawn_error = spawned ? ERROR_SUCCESS : GetLastError();
  Check(spawned != FALSE, "spawn_real_medium_probe_or_fail_unavailable", false, spawn_error);
  handles.process = child.hProcess; handles.thread = child.hThread;
  Check(WaitForSingleObject(handles.process, 10000) == WAIT_OBJECT_0, "medium_probe_finishes");
  Check(GetExitCodeProcess(handles.process, &medium_exit) != FALSE, "get_medium_probe_exit_code");
  if (medium_exit != 0) {
    std::fprintf(stderr, "Medium child exit=%lu (0x%08lX)\n", medium_exit, medium_exit);
    if (medium_exit >= 0x10000 && medium_exit < 0x20000)
      std::fprintf(stderr, "Medium child USER32 load Win32=%lu\n", medium_exit - 0x10000);
  }
  SetLastError(ERROR_SUCCESS);
  if (!helper_pid) {
    Check(medium_exit == 0, "medium_startup_and_identity");
    return;
  }
  Check(medium_exit == 0, "medium_integrity_verified_helper_identity_and_readonly_rpc");
  medium_verified = true;
}
void SpoofCaller(HWND helper, const wchar_t* root) {
  // Own the exact child handles; no process-name killing or forged registry data.
  struct Child {
    PROCESS_INFORMATION info{}; HANDLE input = nullptr, output = nullptr, job = nullptr;
    ~Child() {
      if (info.hProcess) { if (WaitForSingleObject(info.hProcess, 0) == WAIT_TIMEOUT)
          TerminateProcess(info.hProcess, ERROR_CANCELLED);
        WaitForSingleObject(info.hProcess, 2000); CloseHandle(info.hProcess); }
      if (info.hThread) CloseHandle(info.hThread);
      if (input) CloseHandle(input); if (output) CloseHandle(output); if (job) CloseHandle(job);
    }
  } child;
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  Check(CreatePipe(&child.input, &child.output, &sa, 0) != FALSE, "create_owned_victim_channel");
  SetHandleInformation(child.input, HANDLE_FLAG_INHERIT, 0);
  wchar_t self[MAX_PATH]{}; Check(GetModuleFileNameW(nullptr, self, MAX_PATH) != 0, "fixture_executable_path");
  std::wstring command = L"\"" + std::wstring(self) + L"\" --victim \"" + root + L"\"";
  STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdOutput = child.output; startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
  startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  child.job = CreateJobObjectW(nullptr, nullptr);
  Check(child.job != nullptr, "create_owned_victim_job");
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  Check(SetInformationJobObject(child.job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) != FALSE,
        "victim_dies_if_fixture_is_terminated");
  Check(CreateProcessW(self, &command[0], nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr,
        &startup, &child.info) != FALSE, "start_owned_valid_victim");
  Check(AssignProcessToJobObject(child.job, child.info.hProcess) != FALSE, "assign_owned_victim_job");
  Check(ResumeThread(child.info.hThread) != static_cast<DWORD>(-1), "resume_owned_victim");
  CloseHandle(child.output); child.output = nullptr;
  DWORD available = 0; const ULONGLONG deadline = GetTickCount64() + 5000;
  do {
    Check(PeekNamedPipe(child.input, nullptr, 0, nullptr, &available, nullptr) != FALSE,
          "victim_identity_channel");
    if (available >= sizeof(kh::Snapshot)) break;
    Check(WaitForSingleObject(child.info.hProcess, 0) == WAIT_TIMEOUT, "victim_alive_before_identity");
    Pump(10);
  } while (GetTickCount64() < deadline);
  Check(available >= sizeof(kh::Snapshot), "victim_authenticated_identity_ready");
  kh::Snapshot value{}; DWORD read = 0;
  Check(ReadFile(child.input, &value, sizeof(value), &read, nullptr) && read == sizeof(value), "read_victim_identity");
  Check(value.pid == child.info.dwProcessId && value.pid != GetCurrentProcessId() &&
        value.size == sizeof(value), "victim_identity_is_distinct_child");
  value.sequence = 1000000; value.armed = 0;
  const HWND sender = reinterpret_cast<HWND>(static_cast<uintptr_t>(value.reply));
  COPYDATASTRUCT legacy{}; legacy.dwData = kh::kSnapshotTag; legacy.cbData = sizeof(value); legacy.lpData = &value;
  DWORD_PTR legacy_result = 0;
  Check(SendMessageTimeoutW(helper, WM_COPYDATA, reinterpret_cast<WPARAM>(sender),
        reinterpret_cast<LPARAM>(&legacy), SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &legacy_result) != 0,
        "borrowed_victim_legacy_transport");
  Reject(legacy_result == 0, "borrowed_authenticated_victim_legacy_copydata_rejected");
  Reject(Send(helper, sender, kh::kSnapshotTag, &value, sizeof(value)) == 0,
         "rpc_actual_caller_cannot_spoof_authenticated_victim_disarm");
  kh::StopRequest stop{sizeof(stop), kh::kVersion, value.pid, value.session};
  Reject(Send(helper, sender, kh::kStopTag, &stop, sizeof(stop)) == 0,
         "rpc_actual_caller_cannot_spoof_stop_sender");
  Check(PostMessageW(sender, kVictimFinish, 0, 0) != FALSE, "request_victim_owned_disarm");
  available = 0; const ULONGLONG confirm_deadline = GetTickCount64() + 3000;
  do {
    Check(PeekNamedPipe(child.input, nullptr, 0, nullptr, &available, nullptr) != FALSE, "victim_confirmation_channel");
    if (available >= sizeof(DWORD)) break;
    Pump(10);
  } while (GetTickCount64() < confirm_deadline);
  DWORD confirmed = 0; read = 0;
  Check(available >= sizeof(confirmed) && ReadFile(child.input, &confirmed, sizeof(confirmed), &read, nullptr) &&
        read == sizeof(confirmed) && confirmed == 1, "spoof_did_not_revoke_victim_live_lease", true);
}
void Test(const wchar_t* root, DWORD expected_pid) {
  Check(Hosted(), "hosted_runner_already_elevated_gate");
  Check(kh::RunSelfTest() == 0, "production_state_machine_self_test");
  const auto installed = kh::detail::FullPath(kh::detail::InstallRoot());
  const auto requested = kh::detail::FullPath(root);
  Check(!installed.empty() && !_wcsicmp(installed.c_str(), requested.c_str()), "exact_installed_root");
  HWND helper = nullptr;
  HANDLE process = nullptr;
  const ULONGLONG deadline = GetTickCount64() + 5000;
  do {
    helper = kh::detail::HelperWindow();
    process = kh::detail::OpenHelper(helper);
    if (process) break;
    Pump(25);
  } while (GetTickCount64() < deadline);
  Check(process != nullptr, "installed_elevated_same_user_helper");
  const bool exact_child = GetProcessId(process) == expected_pid;
  CloseHandle(process);
  Check(exact_child, "helper_is_script_owned_child");
  ProbeMedium(expected_pid);
  Windows windows; windows.Focus(windows.edit);
  Check(GetModuleHandleW(L"nova.dll") == nullptr, "no_nova_module_before_rejection_probe");
  uint64_t token = 0; Check(kh::detail::Random64(token), "generate_fixture_nonce");
  auto snapshot = Snapshot(windows, token, 10);
  const auto arm = [&](const kh::Snapshot& s) {
    return Send(helper, windows.reply, kh::kSnapshotTag, &s, sizeof(s));
  };
  Reject(arm(snapshot) == 0, "arm_without_system_nova_module_rejected");
  LoadSystemNova(requested.c_str());
  // Keep the DLL loaded until process teardown; never call its registration/activation exports.
  snapshot = Snapshot(windows, token, 10);
  Reject(Send(helper, windows.reply, kh::kSnapshotTag, &snapshot, sizeof(snapshot) - 1) == 0,
         "truncated_snapshot_rejected");
  auto bad = snapshot; ++bad.version; Reject(arm(bad) == 0, "wrong_version_rejected");
  bad = snapshot; ++bad.size; Reject(arm(bad) == 0, "wrong_payload_size_rejected");
  bad = snapshot; bad.token = 0; Reject(arm(bad) == 0, "zero_nonce_rejected");
  bad = snapshot; ++bad.pid; Reject(arm(bad) == 0, "wrong_sender_pid_rejected");
  bad = snapshot; ++bad.session; Reject(arm(bad) == 0, "wrong_session_rejected");
  bad = snapshot; ++bad.birth; Reject(arm(bad) == 0, "wrong_process_birth_rejected");
  bad = snapshot; bad.reply = reinterpret_cast<uintptr_t>(windows.edit);
  Reject(arm(bad) == 0, "wrong_reply_binding_rejected");
  bad = snapshot; bad.modifier = kh::kCtrl | kh::kAlt;
  Reject(arm(bad) == 0, "combined_modifier_rejected");
  bad = snapshot; bad.mask = 1u << 26; Reject(arm(bad) == 0, "out_of_range_mask_rejected");
  bad = snapshot; bad.foreground_pid = 0; Reject(arm(bad) == 0, "foreground_pid_spoof_rejected");
  bad = snapshot; bad.mask = 0; Reject(arm(bad) == 0, "matched_empty_mask_arm_rejected");
  COPYDATASTRUCT legacy{}; legacy.dwData = kh::kSnapshotTag; legacy.cbData = sizeof(snapshot); legacy.lpData = &snapshot;
  DWORD_PTR legacy_result = 0;
  Check(SendMessageTimeoutW(helper, WM_COPYDATA, reinterpret_cast<WPARAM>(windows.reply),
      reinterpret_cast<LPARAM>(&legacy), SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &legacy_result) != 0,
      "legacy_copydata_transport");
  Reject(legacy_result == 0, "legacy_copydata_snapshot_cannot_arm");
  Check(arm(snapshot) == 3, "authenticated_arm_installs_hook", true);
  Reject(arm(snapshot) == 0, "same_sequence_replay_rejected");
  bad = snapshot; --bad.sequence; Reject(arm(bad) == 0, "older_sequence_replay_rejected");
  bad = snapshot; ++bad.sequence; ++bad.token;
  Reject(arm(bad) == 0, "foreign_nonce_cannot_replace_live_lease");
  bad.armed = 0; Reject(arm(bad) == 0, "foreign_nonce_cannot_disarm_live_lease");
  ++snapshot.sequence; Check(arm(snapshot) == 2, "newer_same_identity_refresh_accepted", true);
  kh::PollRequest poll{}; poll.size = sizeof(poll); poll.version = kh::kVersion;
  poll.pid = snapshot.pid; poll.reply = snapshot.reply; poll.birth = snapshot.birth;
  poll.token = snapshot.token + 1; poll.sequence = 1;
  Reject(Send(helper, windows.reply, kh::kPollTag, &poll, sizeof(poll)) == 0,
         "foreign_nonce_poll_rejected_without_events");
  Reject(Send(helper, windows.reply, kh::kPollTag, &poll, sizeof(poll) - 1) == 0,
         "truncated_poll_rejected");
  Reject(Send(helper, windows.reply, 0, &snapshot, sizeof(snapshot)) == 0,
         "unknown_copydata_tag_rejected");
  kh::StopRequest stop{sizeof(stop), kh::kVersion, GetCurrentProcessId(), snapshot.session};
  Reject(Send(helper, windows.reply, kh::kStopTag, &stop, sizeof(stop)) == 0,
         "fixture_cannot_impersonate_novaplugins_stop");
  Check(IsWindow(helper) != FALSE, "rejected_stop_preserves_helper", true);
  snapshot.armed = 0; ++snapshot.sequence;
  Check(arm(snapshot) == 1, "authorized_disarm_accepted", true);
  Reject(arm(snapshot) == 0, "disarm_replay_rejected");
  kh::Client client;
  Check(client.Update(windows.reply, windows.main, true, kh::kCtrl, kh::kScopeMatched, 1),
        "real_client_update_accepted", true);
  Check(client.Ready(), "real_client_ready", true);
  client.Close(); Check(!client.Ready(), "real_client_close_revokes_ready", true);
  snapshot = Snapshot(windows, token, 100);
  Check(arm(snapshot) == 3, "arm_for_ttl_probe", true);
  Pump(kh::kTtlMs + 400);
  snapshot.armed = 0; ++snapshot.sequence;
  Reject(arm(snapshot) == 0, "expired_lease_disarm_rejected_proves_ttl_clear");
  snapshot = Snapshot(windows, token, 200);
  Check(arm(snapshot) == 3, "rearm_after_ttl_starts_new_context", true);
  Pump(kh::kTtlMs + 400);
  ++snapshot.sequence;
  Check(arm(snapshot) == 3, "expired_refresh_reauthenticates_new_context", true);
  SetFocus(windows.other); Pump(300);
  snapshot.armed = 0; ++snapshot.sequence;
  Reject(arm(snapshot) == 0, "changed_edit_focus_revokes_old_lease");
  windows.Focus(windows.edit);
  Check(client.Update(windows.reply, windows.main, true, kh::kAlt, kh::kScopeMatched, 1),
        "real_client_alt_rearm", true);
  client.Close();
  ShowWindow(windows.main, SW_HIDE); Pump(100);
  Reject(!client.Update(windows.reply, windows.main, true, kh::kCtrl, 0, 1),
         "nonforeground_client_update_rejected");
  Check(!client.Ready(), "failed_update_never_ready", true);
  SpoofCaller(helper, root);
}
void Result(const char* status) {
  std::printf("{\"status\":\"%s\",\"caller_arch\":\"%s\",\"medium_probe_verified\":%s,\"medium_token_source\":\"%s\",\"checks\":%u,\"rejection_checks\":%u,"
      "\"lifecycle_checks\":%u,\"last_check\":\"%s\",\"spawn_api\":\"%s\",\"spawn_error\":%lu,"
      "\"required_privilege\":\"%s\",\"privilege_enabled\":%s,\"privilege_enable_error\":%lu,"
      "\"medium_probe_exit_code\":%lu,"
      "\"scope\":\"installed elevated helper; kernel-authenticated local RPC auth/replay/nonce/stop rejection; "
      "system nova.dll load only; Client Update Ready Close; TTL/focus lease revocation; no generated keys; "
      "does not verify physical capture, navigation or UAC\",\"generated_key_events\":0}\n",
      status, sizeof(void*) == 8 ? "x64" : "x86", medium_verified ? "true" : "false", medium_source, checks,
      rejection_checks, lifecycle_checks, failed_check, spawn_api, spawn_error, required_privilege,
      privilege_enabled ? "true" : "false", privilege_enable_error, medium_exit);
}
}
int wmain(int argc, wchar_t** argv) {
  if (argc == 2 && !wcscmp(argv[1], L"--self-test")) return kh::RunSelfTest();
  if (argc == 2 && !wcscmp(argv[1], L"--medium-startup-child")) return MediumIdentity();
  if (argc == 2 && !wcscmp(argv[1], L"--medium-startup") && Hosted()) {
    try {
      ProbeMedium(0);
      Result("startup-only");
      return 0;
    } catch (const std::exception& error) {
      std::fprintf(stderr, "Medium startup failed: %s (Win32=%lu)\n", error.what(), failed_error);
      Result("failed");
      return 1;
    }
  }
  if (argc == 3 && !wcscmp(argv[1], L"--medium-probe"))
    return MediumProbe(static_cast<DWORD>(wcstoul(argv[2], nullptr, 10)));
  if (argc == 3 && !wcscmp(argv[1], L"--victim") && Hosted()) {
    try { return Victim(argv[2]); } catch (...) { return 3; }
  }
  // Guard before creating any window, loading the IME, or touching the live helper.
  if (argc != 5 || wcscmp(argv[1], L"--test") || !Hosted()) {
    std::fputs("Hosted already-admin fixture only; use --self-test for non-live validation.\n", stderr);
    return 2;
  }
  try {
    wchar_t* end = nullptr; const unsigned long pid = wcstoul(argv[4], &end, 10);
    Check(!wcscmp(argv[2], L"--installed-root") && pid && end && !*end, "valid_test_arguments");
    Test(argv[3], static_cast<DWORD>(pid)); Result("passed"); return 0;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "IPC smoke failed: %s (Win32=%lu)\n", error.what(), failed_error);
    Result("failed"); return 1;
  }
}
