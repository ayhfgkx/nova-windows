"""Source contracts only: never launch the fixture, helper, IPC, UAC or installer."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).with_name("hook_host_ipc_test.cpp").read_text(encoding="utf-8-sig")
PROBE = SOURCE.split("void ProbeMedium(DWORD helper_pid) {", 1)[1].split("void SpoofCaller(", 1)[0]
IDENTITY = SOURCE.split("int MediumIdentity() {", 1)[1].split("int MediumProbe(", 1)[0]
MEDIUM = SOURCE.split("int MediumProbe(DWORD expected_pid) {", 1)[1].split("void ProbeMedium(", 1)[0]


class MediumProbeContracts(unittest.TestCase):
    def test_only_filtered_own_primary_uses_as_user(self):
        linked, restricted = PROBE.split("const bool restricted_primary = !handles.low;", 1)
        self.assertIn("type == TokenElevationTypeLimited", linked)
        self.assertIn("DuplicateTokenEx(linked.LinkedToken, MAXIMUM_ALLOWED", linked)
        self.assertIn("CreateRestrictedToken(handles.current, LUA_TOKEN | DISABLE_MAX_PRIVILEGE, 1, &disabled", restricted)
        self.assertIn('Check(!filtered.TokenIsElevated, "medium_primary_not_elevated")', restricted)
        self.assertIn('spawn_api = restricted_primary ? "CreateProcessAsUserW" : "CreateProcessWithTokenW";', PROBE)
        self.assertNotIn("ALL_ACCESS", PROBE)
        self.assertNotIn('L"SeAssignPrimaryTokenPrivilege"', PROBE)
        self.assertNotIn("LOGON_WITH_PROFILE", PROBE)

    def test_route_checks_caller_privilege_and_partial_assignment(self):
        self.assertIn('required_privilege = restricted_primary ? "SeIncreaseQuotaPrivilege" : "SeImpersonatePrivilege";', PROBE)
        self.assertIn('LookupPrivilegeValueW(nullptr, restricted_primary ? L"SeIncreaseQuotaPrivilege" : L"SeImpersonatePrivilege",', PROBE)
        self.assertRegex(PROBE, r"SetLastError\(ERROR_SUCCESS\);\s*const BOOL adjusted = AdjustTokenPrivileges\(handles.current,[^;]+;\s*privilege_enable_error = GetLastError\(\);")
        self.assertIn("privilege_enabled = adjusted != FALSE && privilege_enable_error != ERROR_NOT_ALL_ASSIGNED;", PROBE)
        self.assertIn('Check(privilege_enabled, "enable_medium_spawn_privilege", false, privilege_enable_error);', PROBE)
        self.assertLess(PROBE.index("Check(privilege_enabled,"), PROBE.index("const BOOL spawned"))

    def test_both_routes_use_the_real_unicode_environment(self):
        self.assertIn("handles.environment = GetEnvironmentStringsW();", PROBE)
        self.assertIn('Check(handles.environment != nullptr, "inherit_medium_probe_environment");', PROBE)
        self.assertIn("if (environment) FreeEnvironmentStringsW(environment);", PROBE)
        self.assertIn("const DWORD flags = DETACHED_PROCESS | CREATE_UNICODE_ENVIRONMENT;", PROBE)
        # A console-subsystem child started with a console-allocation flag makes
        # the kernel start conhost.exe under the restricted medium token, which
        # fails DLL initialization with STATUS_DLL_INIT_FAILED (0xC0000142).
        code = "\n".join(line for line in PROBE.splitlines()
                        if not line.strip().startswith("//"))
        self.assertNotIn("CREATE_NO_WINDOW", code)
        self.assertNotIn("CREATE_NEW_CONSOLE", code)
        compact = ' '.join(PROBE.split())
        self.assertIn('restricted_primary ? CreateProcessAsUserW(handles.low, self, &command[0], nullptr, nullptr, FALSE, flags, handles.environment, nullptr, &startup, &child) : CreateProcessWithTokenW(handles.low, 0, self, &command[0], flags, handles.environment, nullptr, &startup, &child);', compact)
        self.assertNotRegex(SOURCE, r"SetEnvironmentVariable|_w?putenv|GITHUB_ACTIONS=")

    def test_preflight_never_sets_installed_rpc_success(self):
        self.assertIn('L"--medium-startup") && Hosted()', SOURCE)
        self.assertIn('L"--medium-startup-child")) return MediumIdentity();', SOURCE)
        self.assertIn('Result("startup-only")', SOURCE)
        self.assertRegex(PROBE, r'if \(!helper_pid\) \{\s*Check\(medium_exit == 0, "medium_startup_and_identity"\);\s*return;\s*\}')
        self.assertEqual(1, SOURCE.count('medium_verified = true;'))
        self.assertIn('ProbeMedium(expected_pid);', SOURCE)
        self.assertIn('if (!expected_pid) return 34;', MEDIUM)
        self.assertIn('const int identity = MediumIdentity();', MEDIUM)
        self.assertIn('if (identity) return identity;', MEDIUM)
        workflow = (Path(__file__).resolve().parents[2] / '.github/workflows/nova-installer.yml').read_text(encoding='utf-8')
        self.assertLess(workflow.index('& $fixture --medium-startup'), workflow.index('Build x64 and Win32 binaries'))
        self.assertEqual(workflow.count('./nova/tests/run_hook_host_ipc_smoke.ps1'), 2)

    def test_errors_are_saved_before_cleanup_and_reported_from_storage(self):
        self.assertIn("if (!ok) { failed_error = error ? error : GetLastError(); throw std::runtime_error(label); }", SOURCE)
        self.assertRegex(PROBE, r'const DWORD set_error = set \? ERROR_SUCCESS : GetLastError\(\);\s*FreeSid\(sid\); Check\(set, "set_real_medium_integrity", false, set_error\);')
        self.assertRegex(PROBE, r'&startup, &child\);\s*spawn_error = spawned \? ERROR_SUCCESS : GetLastError\(\);\s*Check\(spawned != FALSE, "spawn_real_medium_probe_or_fail_unavailable", false, spawn_error\);')
        catch = SOURCE.split("catch (const std::exception& error) {", 1)[1]
        self.assertIn("error.what(), failed_error", catch)
        self.assertNotIn("GetLastError()", catch)
        for field in ("spawn_api", "spawn_error", "required_privilege", "privilege_enabled", "privilege_enable_error"):
            self.assertIn('\\"' + field + '\\"', SOURCE)

    def test_exit_code_is_recorded_and_required_by_both_gates(self):
        self.assertIn('GetExitCodeProcess(handles.process, &medium_exit)', PROBE)
        self.assertLess(PROBE.index('Check(medium_exit == 0,'), PROBE.index('medium_verified = true;'))
        self.assertIn(r'\"medium_probe_exit_code\":%lu', SOURCE)
        wrapper = Path(__file__).with_name('run_hook_host_ipc_smoke.ps1').read_text(encoding='utf-8-sig')
        self.assertIn('$observation.medium_probe_exit_code -ne 0', wrapper)

    def test_medium_inherits_the_hosted_default_desktop(self):
        self.assertIn('Check(DefaultDesktop(), "medium_parent_on_default_desktop")', PROBE)
        self.assertIn('startup.lpDesktop = nullptr;', PROBE)
        self.assertNotIn('winsta0', PROBE.lower())
        root = Path(__file__).resolve().parents[2]
        for script in ('nova/tests/run_hook_host_ipc_smoke.ps1', '.github/workflows/nova-installer.yml'):
            self.assertIn('/DELAYLOAD:user32.dll', (root / script).read_text(encoding='utf-8'))
        self.assertIn('LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)', IDENTITY)
        self.assertIn('if (!DefaultDesktop()) return 47;', IDENTITY)
        self.assertIn('kh::detail::OpenHelper(helper)', MEDIUM)
        self.assertNotIn('SetUserObjectSecurity', SOURCE)

    def test_medium_identity_and_readonly_rpc_stay_mandatory(self):
        self.assertIn("if (!HostedRunner()) return 36;", IDENTITY)
        self.assertIn('return HostedRunner() && kh::detail::Elevated(GetCurrentProcess());', SOURCE)
        self.assertIn("level < SECURITY_MANDATORY_MEDIUM_RID || level >= SECURITY_MANDATORY_HIGH_RID", IDENTITY)
        self.assertIn("if (!elevation_read) return 48;", IDENTITY)
        self.assertIn("if (elevation.TokenIsElevated) return 32;", IDENTITY)
        self.assertIn("GetProcessId(process) == expected_pid", MEDIUM)
        self.assertIn("kh::detail::Send(helper, nullptr, 0, &malformed, sizeof(malformed), 1000, &result)", MEDIUM)
        self.assertIn("result == 0 ? 0 : 35", MEDIUM)
        self.assertNotIn("return 0;", MEDIUM)
        self.assertLess(PROBE.index('"medium_integrity_verified_helper_identity_and_readonly_rpc"'), PROBE.index("medium_verified = true;"))


if __name__ == "__main__":
    unittest.main()
