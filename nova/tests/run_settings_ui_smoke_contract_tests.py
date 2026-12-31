"""Source/PowerShell-AST contracts only: never launch Nova or touch live user data."""
from pathlib import Path
import shutil
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]
SMOKE = ROOT / "nova/tests/settings_ui_smoke.ps1"
SOURCE = SMOKE.read_text(encoding="utf-8-sig")
INSTALLER_SMOKE = (ROOT / "nova/tests/installer_smoke.ps1").read_text(encoding="utf-8-sig")
PACKAGE = (ROOT / "nova/win-setup/package-installer.ps1").read_text(encoding="utf-8-sig")
WORKFLOW = (ROOT / ".github/workflows/nova-installer.yml").read_text(encoding="utf-8-sig")


def function(name):
    start = SOURCE.index("function " + name)
    end = SOURCE.index("\n}\n", start) + 3
    return SOURCE[start:end]


class SettingsSmokeContracts(unittest.TestCase):
    def test_hosted_gate_and_no_plugin_package_import(self):
        self.assertIn("[Parameter(Mandatory = $true)][string]$Deployer,", SOURCE)
        self.assertIn("[Parameter(Mandatory = $true)][string]$Receipt", SOURCE)
        self.assertNotIn("PluginPackage", SOURCE)
        gate = SOURCE.index("$env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_ENVIRONMENT -cne 'github-hosted'")
        self.assertLess(gate, SOURCE.index("Add-Type"))
        self.assertLess(gate, SOURCE.index("Start-Process"))
        self.assertNotRegex(SOURCE, r"(?i)-Verb\s+RunAs|Start-Process[^\n]*NovaKeyHookHost|Skip.*Gate|Allow.*Local")

    def test_both_plugins_are_bundled_and_not_copied_to_user_plugins(self):
        for plugin_id in ("keymap-letter-cursor", "aux-code-hint"):
            self.assertIn(plugin_id, SOURCE)
            self.assertIn(plugin_id, INSTALLER_SMOKE)
        self.assertIn("$result.fresh_user_plugins", SOURCE)
        self.assertIn("$result.fresh_settings", SOURCE)
        self.assertIn("$result.letter_cursor_plugin_bundled = $true", SOURCE)
        self.assertIn("$result.aux_code_hint_plugin_bundled = $true", SOURCE)
        self.assertIn("$receipt['letter_cursor_plugin_bundled'] = $true", INSTALLER_SMOKE)
        self.assertIn("$receipt['aux_code_hint_plugin_bundled'] = $true", INSTALLER_SMOKE)

    def test_installer_copies_pinned_plugins_before_nsis(self):
        self.assertIn("$bundledPluginIds = @('keymap-letter-cursor', 'aux-code-hint')", PACKAGE)
        self.assertIn("plugin_source_commit", PACKAGE)
        self.assertLess(PACKAGE.index("Copy-Item -LiteralPath $entry.FullName"), PACKAGE.index("& $MakeNsis"))
        self.assertIn("$env:NOVA_PLUGINS_COMMIT", INSTALLER_SMOKE)

    def test_ui_checks_installed_plugin_cards_without_import(self):
        card = function("Open-PluginCard")
        self.assertIn("BM_CLICK: installed page", card)
        self.assertIn("SetText($search, $PluginId)", card)
        self.assertIn("ID：", card)
        self.assertIn("Open-PluginSettings", SOURCE)
        self.assertIn("Open-PluginCard 'aux-code-hint'", SOURCE)

    def test_letter_settings_defaults_and_values_persist(self):
        for assertion in ("Wrong manifest default:", "Assert-Saved $setting.key", "did not persist after reopen."):
            self.assertIn(assertion, SOURCE)
        self.assertIn("key = 'priority'; entries = @('从左到右', '低确定性优先'); values = @('left', 'uncertain'); default = 0", SOURCE)
        self.assertIn("key = 'hook'; entries = @('禁用', '开启'); values = @('off', 'on'); default = 0", SOURCE)
        self.assertNotIn("PluginPackage", SOURCE)

    def test_workflow_has_one_installer_release_and_no_plugin_artifact(self):
        self.assertNotIn("plugin-package:", WORKFLOW)
        self.assertIn("NOVA_PLUGINS_COMMIT", WORKFLOW)
        self.assertIn("publish-release:", WORKFLOW)
        self.assertEqual(WORKFLOW.count("actions/download-artifact@v4"), 4)
        self.assertIn("installer-smoke:", WORKFLOW)
        self.assertIn("needs: [source-tests, installer-build, installer]", WORKFLOW)
        self.assertIn("needs: [source-tests, installer-build, installer, installer-smoke]", WORKFLOW)
        self.assertIn("needs.installer.result == 'success'", WORKFLOW)
        self.assertLess(WORKFLOW.index("name: Upload installer, checksum and build sources"), WORKFLOW.index("name: Download packaged installer and smoke inputs"))
        self.assertNotIn("keymap-letter-cursor.novaplugin", WORKFLOW)
        self.assertNotIn("independent-plugin", WORKFLOW)
        self.assertNotIn("-PluginPackage", WORKFLOW)

    def test_only_owned_process_is_closed_or_stopped(self):
        self.assertNotIn("ResizeForSmoke", SOURCE)
        self.assertIn("Core option button is hidden: $id", SOURCE)
        self.assertIn("Assert-InClient $window $control", SOURCE)
        self.assertEqual(SOURCE.count("Start-Process"), 1)
        self.assertIn("$script:process = Start-Process -FilePath $Exe -ArgumentList $Arguments -PassThru", SOURCE)
        self.assertEqual(SOURCE.count(".Kill()"), 1)
        self.assertIn("$script:process.Kill(); [void]$script:process.WaitForExit(10000)", SOURCE)
        self.assertIn("$script:process.WaitForExit(60000)", SOURCE)
        self.assertNotIn("Stop-Process", SOURCE)
        self.assertNotIn("GetProcessById", SOURCE)

    def test_powershell_ast_without_running_script(self):
        pwsh = shutil.which("pwsh")
        if not pwsh:
            self.skipTest("pwsh unavailable; source contracts still run")
        literal = str(SMOKE).replace("'", "''")
        command = r"""$ErrorActionPreference = 'Stop'
$tokens = $null; $errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile('__SMOKE__', [ref]$tokens, [ref]$errors)
if ($errors.Count) { throw ($errors.Message -join '; ') }
$parameters = @($ast.ParamBlock.Parameters | ForEach-Object { $_.Name.VariablePath.UserPath })
if (($parameters -join ',') -cne 'Deployer,Receipt') { throw 'Only Deployer and Receipt are accepted.' }
$functions = @($ast.FindAll({ param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] }, $true))
foreach ($name in @('Open-Window', 'Close-Window', 'Open-PluginCard', 'Open-PluginSettings')) {
    if (@($functions | Where-Object { $_.Name -eq $name }).Count -ne 1) { throw "Missing function: $name" }
}
Write-Output 'PASS: PowerShell AST only; no smoke execution'
""".replace("__SMOKE__", literal)
        subprocess.run([pwsh, "-NoProfile", "-NonInteractive", "-Command", command], check=True, timeout=30)


if __name__ == "__main__":
    unittest.main()
