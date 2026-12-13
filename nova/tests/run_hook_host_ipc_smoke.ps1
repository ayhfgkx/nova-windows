[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$InstalledRoot,
    [Parameter(Mandatory = $true)][string]$Receipt,
    [ValidateSet('x64', 'x86')][string]$Arch = 'x64'
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
# No registry writes, installation, elevation requests, or live work outside hosted CI.
if ($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_ENVIRONMENT -cne 'github-hosted') {
    throw 'IPC smoke is allowed only on a disposable GitHub-hosted Actions runner.'
}
if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) { throw 'Windows is required.' }
if (![Environment]::Is64BitProcess -or $env:VSCMD_ARG_TGT_ARCH -cne $Arch) { throw 'Use 64-bit PowerShell with the requested x64/x86 VS developer environment.' }
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
try {
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    if (!$principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Runner must already be elevated; this test never requests UAC.'
    }
} finally { $identity.Dispose() }
$InstalledRoot = (Resolve-Path -LiteralPath $InstalledRoot).Path
$Receipt = [IO.Path]::GetFullPath($Receipt)
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../..')).Path
$build = Join-Path $repo "build/hook-host-ipc-smoke-$Arch"
$helperPath = (Resolve-Path -LiteralPath (Join-Path $InstalledRoot 'NovaKeyHookHost.exe')).Path
if (!(Test-Path -LiteralPath (Join-Path $InstalledRoot 'NovaPlugins.exe') -PathType Leaf)) {
    throw 'Installed NovaPlugins.exe is required; no installation is performed by this script.'
}
$systemDir = if ($Arch -ceq 'x86') { Join-Path $env:WINDIR 'SysWOW64' } else { Join-Path $env:WINDIR 'System32' }
$systemDll = Join-Path $systemDir 'nova.dll'
if (!(Test-Path -LiteralPath $systemDll -PathType Leaf)) { throw 'Installed system nova.dll is required.' }
$compiler = (Get-Command cl.exe -ErrorAction Stop).Source
# Never terminate or connect to a helper already owned by another test/session.
if (@(Get-Process -Name NovaKeyHookHost -ErrorAction SilentlyContinue).Count) {
    throw 'A helper already exists; refusing to interfere with an unowned process.'
}
New-Item -ItemType Directory -Path $build -Force | Out-Null
New-Item -ItemType Directory -Path ([IO.Path]::GetDirectoryName($Receipt)) -Force | Out-Null
$fixturePath = Join-Path $build 'hook_host_ipc_test.exe'
$objectPath = Join-Path $build 'hook_host_ipc_test.obj'
$stdoutPath = Join-Path $build 'fixture.stdout.json'
$stderrPath = Join-Path $build 'fixture.stderr.txt'
$helper = $null
$fixture = $null
$result = [ordered]@{
    status = 'running'; error = $null; installed_root = $InstalledRoot; caller_arch = $Arch
    helper = $helperPath; helper_sha256 = (Get-FileHash -LiteralPath $helperPath -Algorithm SHA256).Hash
    system_dll = $systemDll; system_dll_sha256 = (Get-FileHash -LiteralPath $systemDll -Algorithm SHA256).Hash
    fixture_sha256 = $null; helper_pid = $null; checks = 0; rejection_checks = 0; lifecycle_checks = 0
    generated_key_events = 0; observation = $null; medium_probe_verified = $false; medium_token_source = 'unavailable'
    scope = 'Real installed helper kernel-authenticated local RPC authentication and lease lifecycle on a hosted interactive desktop. No SendInput, IME registration/activation, UAC request, registry mutation, or physical-key capture assertion.'
    cleanup = 'not-started'
}
try {
    $compileArgs = @('/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/utf-8', "/I$repo/include", "/Fo$objectPath", "/Fe$fixturePath", (Join-Path $PSScriptRoot 'hook_host_ipc_test.cpp'), 'user32.lib', 'advapi32.lib', 'shell32.lib', 'gdi32.lib', 'delayimp.lib', '/link', '/DELAYLOAD:user32.dll')
    & $compiler @compileArgs
    if ($LASTEXITCODE -ne 0) { throw 'IPC fixture compilation failed.' }
    $result.fixture_sha256 = (Get-FileHash -LiteralPath $fixturePath -Algorithm SHA256).Hash
    & $fixturePath --self-test
    if ($LASTEXITCODE -ne 0) { throw 'Shared production policy self-test failed.' }
    # Current process is already admin: do not use RunAs or persistent tasks.
    $helper = Start-Process -FilePath $helperPath -WorkingDirectory $InstalledRoot -PassThru
    $result.helper_pid = $helper.Id
    # Startup is disarmed. Only the fixture publishes bounded single-letter fixture leases (no keys are generated).
    if ($helper.WaitForExit(500)) { throw "Owned helper exited during startup: $($helper.ExitCode)" }
    $arguments = '--test --installed-root "{0}" {1}' -f $InstalledRoot, $helper.Id
    $fixture = Start-Process -FilePath $fixturePath -ArgumentList $arguments -PassThru -RedirectStandardOutput $stdoutPath -RedirectStandardError $stderrPath
    if (!$fixture.WaitForExit(30000)) { throw 'IPC fixture timed out (interactive desktop may be unavailable).' }
    $fixture.WaitForExit()
    $text = [IO.File]::ReadAllText($stdoutPath)
    if ($text.Trim()) { $result.observation = $text | ConvertFrom-Json }
    if ($fixture.ExitCode -ne 0) {
        $detail = [IO.File]::ReadAllText($stderrPath)
        throw "IPC fixture failed ($($fixture.ExitCode)); no cases skipped. $detail"
    }
    $observation = $result.observation
    if ($null -eq $observation -or $observation.status -cne 'passed' -or $observation.caller_arch -cne $Arch -or $observation.checks -lt 50 -or $observation.rejection_checks -lt 20 -or $observation.lifecycle_checks -lt 12 -or $observation.generated_key_events -ne 0 -or !$observation.medium_probe_verified -or $observation.medium_probe_exit_code -ne 0 -or $observation.medium_token_source -cnotin @('uac-limited', 'restricted-medium') -or $observation.scope -notmatch 'kernel-authenticated local RPC' -or $observation.scope -notmatch 'no generated keys') {
        throw 'Fixture receipt has insufficient assertions or an unexpected scope.'
    }
    $result.medium_probe_verified = $observation.medium_probe_verified
    $result.medium_token_source = $observation.medium_token_source
    $result.checks = $observation.checks
    $result.rejection_checks = $observation.rejection_checks
    $result.lifecycle_checks = $observation.lifecycle_checks
    $result.status = 'passed'
} catch {
    $result.status = 'failed'; $result.error = $_.Exception.Message
    throw
} finally {
    # Kill only held Process objects created by this invocation, never process-name lookup.
    try {
        if ($null -ne $fixture -and !$fixture.HasExited) { $fixture.Kill(); $fixture.WaitForExit() }
        if ($null -ne $helper -and !$helper.HasExited) { $helper.Kill(); $helper.WaitForExit() }
        $result.cleanup = 'owned-children-exited'
    } catch {
        $result.status = 'failed'; $result.cleanup = 'failed: ' + $_.Exception.Message
    } finally {
        if ($null -ne $fixture) { $fixture.Dispose() }
        if ($null -ne $helper) { $helper.Dispose() }
        $result | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $Receipt -Encoding utf8
    }
}
if ($result.status -cne 'passed') { throw 'IPC smoke cleanup failed; see receipt.' }
