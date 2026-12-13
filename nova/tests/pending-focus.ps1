# 星语 #45 失焦实测（nova/tests/test-pending-focus.sh 通过 schtasks /IT 在已登录的桌面会话里运行）。
# 只做操作和读数，结果写成 JSON，判定在 Mac 端。会改的设置都先备份，结束时恢复：
#   HKCU\Software\Nova 的 NovaLayout、NovaInlineCandidate、NovaPluginsGen，
#   NovaPluginsEnabled\pending-punctuation；用户目录里没有「标点暂存」插件时临时装上，结束时删掉。
# -InstallOnly：只静默安装 -Installer 指定的安装包（要管理员，单独一个提权任务跑）。
param([string]$Dir, [string]$Out, [string]$Installer = "", [switch]$InstallOnly)
$ErrorActionPreference = 'Stop'
$log = New-Object System.Collections.Generic.List[string]
function Log([string]$m) { $log.Add(("{0:HH:mm:ss.fff} {1}" -f (Get-Date), $m)) }
$results = [ordered]@{ cases = [ordered]@{}; log = $log; error = $null; hosts = [ordered]@{} }
function Save-Results {
  $results | ConvertTo-Json -Depth 6 | Out-File -FilePath $Out -Encoding utf8
  Set-Content -Path "$Out.done" -Value done -Encoding ASCII
}

if ($InstallOnly) {
  try {
    Log "install $Installer"
    $p = Start-Process -FilePath $Installer -ArgumentList '/S' -Wait -PassThru
    Log "installer exit $($p.ExitCode)"
    if ($p.ExitCode -ne 0) { $results.error = "installer exit $($p.ExitCode)" }
    Start-Sleep -Seconds 5
  } catch { $results.error = "install: $_" }
  Save-Results
  exit 0
}

Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class In {
  [DllImport("user32.dll")] static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] static extern uint MapVirtualKey(uint code, uint type);
  [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] static extern void mouse_event(uint flags, int dx, int dy, uint data, UIntPtr extra);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  public static void Down(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void Up(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
  public static void Click(int x, int y) {
    SetCursorPos(x, y);
    mouse_event(2, 0, 0, 0, UIntPtr.Zero);
    mouse_event(4, 0, 0, 0, UIntPtr.Zero);
  }
}
"@
[In]::SetProcessDPIAware() | Out-Null
$AE = [System.Windows.Automation.AutomationElement]
$VP = [System.Windows.Automation.ValuePattern]::Pattern

function Tap([byte]$vk) { [In]::Down($vk); Start-Sleep -Milliseconds 30; [In]::Up($vk); Start-Sleep -Milliseconds 80 }
function Type-Keys([string]$s) {
  foreach ($c in $s.ToCharArray()) {
    switch ($c) {
      ',' { Tap 0xBC }
      ' ' { Tap 0x20 }
      default { Tap ([byte][char]([string]$c).ToUpper()) }
    }
  }
}
function Alt-Tab { [In]::Down(0x12); Start-Sleep -Milliseconds 80; Tap 0x09; Start-Sleep -Milliseconds 80; [In]::Up(0x12) }

function Box($h, [string]$id) {
  $c1 = New-Object System.Windows.Automation.PropertyCondition($AE::ProcessIdProperty, $h.Proc.Id)
  $win = $AE::RootElement.FindFirst([System.Windows.Automation.TreeScope]::Children, $c1)
  if (-not $win) { throw "window $($h.Name) not found" }
  $c2 = New-Object System.Windows.Automation.PropertyCondition($AE::AutomationIdProperty, $id)
  $el = $win.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $c2)
  if (-not $el) { throw "$id in $($h.Name) not found" }
  $el
}
function Read-Box($h, [string]$id) { (Box $h $id).GetCurrentPattern($VP).Current.Value }
function Click-Box($h, [string]$id) {
  $r = (Box $h $id).Current.BoundingRectangle
  # 点在框的右半边：文字都很短，光标落在文字末尾。
  [In]::Click([int]($r.X + $r.Width * 0.8), [int]($r.Y + $r.Height / 2))
  Start-Sleep -Milliseconds 400
}
function Clear-Box($h, [string]$id) { (Box $h $id).GetCurrentPattern($VP).SetValue('') }

function Start-NovaHost([string]$name, [int]$left, [int]$boxes) {
  $ready = Join-Path $Dir "$name.ready"
  Remove-Item $ready -ErrorAction SilentlyContinue
  $argList = @('-NoProfile', '-STA', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $Dir 'pending-focus-host.ps1'),
            '-Title', "NovaFocus$name", '-Boxes', $boxes, '-Left', $left, '-Ready', $ready)
  $p = Start-Process -FilePath powershell.exe -ArgumentList $argList -PassThru
  for ($i = 0; $i -lt 150 -and -not (Test-Path $ready); $i++) { Start-Sleep -Milliseconds 100 }
  if (-not (Test-Path $ready)) { throw "host $name not ready" }
  $hr = (Get-Content $ready -Raw).Trim()
  $results.hosts[$name] = $hr
  Log "host $name pid $($p.Id) $hr"
  [pscustomobject]@{ Proc = $p; Name = $name }
}

$K = 'HKCU:\Software\Nova'
$KP = "$K\NovaPluginsEnabled"
function Get-Val([string]$path, [string]$name) {
  $p = Get-ItemProperty -Path $path -Name $name -ErrorAction SilentlyContinue
  if ($p) { $p.$name } else { $null }
}
function Put-Val([string]$path, [string]$name, $value, [string]$type) {
  if ($null -eq $value) { Remove-ItemProperty -Path $path -Name $name -ErrorAction SilentlyContinue }
  else { Set-ItemProperty -Path $path -Name $name -Value $value -Type $type }
}
function Bump-Gen { $g = Get-Val $K 'NovaPluginsGen'; if ($null -eq $g) { $g = 0 }; Put-Val $K 'NovaPluginsGen' ([int]$g + 1) DWord }
function Set-Config([int]$pending, [int]$inline) {
  if (-not (Test-Path $KP)) { New-Item -Path $KP | Out-Null }
  Put-Val $K 'NovaLayout' 'quanpin' String
  Put-Val $K 'NovaInlineCandidate' $inline DWord
  Put-Val $KP 'pending-punctuation' $pending DWord
  Bump-Gen
  Log "config pending=$pending inline=$inline"
}

$backup = [ordered]@{
  layout = Get-Val $K 'NovaLayout'
  inline = Get-Val $K 'NovaInlineCandidate'
  pending = Get-Val $KP 'pending-punctuation'
}
$userDir = Get-Val $K 'RimeUserDir'
if (-not $userDir) { $userDir = Join-Path $env:APPDATA 'Nova' }
$pluginDir = Join-Path $userDir 'plugins\pending-punctuation'
$pluginInstalled = $false
$hosts = @()

# 每个用例前：先清空所有框（UI Automation 的 SetValue 会把键盘焦点带走，所以放在最前面），
# 再点 B、点 A，让 Alt+Tab 一定切到 B、按键一定进 A 的第一个框；Esc 清掉残留的组字和暂存。
function Prep($A, $B) {
  Clear-Box $A 'box1'; Clear-Box $A 'box2'; Clear-Box $B 'box1'
  Click-Box $B 'box1'
  Tap 0x1B; Tap 0x1B
  Click-Box $A 'box1'
  Tap 0x1B; Tap 0x1B
  Start-Sleep -Milliseconds 300
}
# 等输入法就绪：刚装完或刚换设置时服务可能还在重启，按键会被当成英文直接打进框里。
# 反复打 nihao 空格直到出「你好」（比较 Unicode 码点，脚本里不放中文），最多约 15 秒。
function Wait-Ready($A, $B, [string]$tag) {
  $want = [string][char]0x4F60 + [char]0x597D
  for ($i = 1; $i -le 6; $i++) {
    Prep $A $B; Type-Keys 'nihao '; Start-Sleep -Milliseconds 600
    $got = Read-Box $A 'box1'
    if ($got -eq $want) { Log "$tag ready after $i try"; return }
    Log "$tag not ready ($i): $got"
    Tap 0x1B; Tap 0x1B
    Start-Sleep -Seconds 2
  }
  Log "$tag never ready"
}
function Run-Case([string]$name, [scriptblock]$body) {
  try {
    $r = & $body
    $results.cases[$name] = $r
    Log "$name -> $($r | ConvertTo-Json -Compress)"
  } catch {
    $results.cases[$name] = [ordered]@{ error = "$_" }
    Log "$name ERROR $_"
  }
}
function Stop-Hosts { foreach ($h in $script:hosts) { Stop-Process -Id $h.Proc.Id -Force -ErrorAction SilentlyContinue }; $script:hosts = @(); Start-Sleep -Milliseconds 500 }
function New-Hosts {
  Stop-Hosts
  $B = Start-NovaHost 'B' 600 1
  $A = Start-NovaHost 'A' 80 2
  $script:hosts = @($A, $B)
  return @($A, $B)
}

try {
  if (-not (Test-Path $pluginDir)) {
    New-Item -ItemType Directory -Path (Split-Path $pluginDir) -Force | Out-Null
    Copy-Item -Path (Join-Path $Dir 'pending-punctuation') -Destination $pluginDir -Recurse
    $pluginInstalled = $true
    Log "plugin copied to $pluginDir"
  }

  foreach ($inline in 0, 1) {
    $tag = if ($inline) { 'pend_inline_on' } else { 'pend_inline_off' }
    Set-Config 1 $inline
    $A, $B = New-Hosts
    Wait-Ready $A $B $tag
    Run-Case "$tag/baseline" { Prep $A $B; Type-Keys 'nihao '; Start-Sleep -Milliseconds 600; [ordered]@{ box1 = Read-Box $A 'box1' } }
    Run-Case "$tag/sanity" {
      Prep $A $B; Type-Keys 'nihao,'; Start-Sleep -Milliseconds 500
      $mid = Read-Box $A 'box1'; Tap 0x20; Start-Sleep -Milliseconds 600
      [ordered]@{ mid = $mid; end = Read-Box $A 'box1' }
    }
    Run-Case "$tag/alt_tab" {
      Prep $A $B; Type-Keys 'nihao,'; Start-Sleep -Milliseconds 500
      $during = Read-Box $A 'box1'; Alt-Tab; Start-Sleep -Milliseconds 1500
      $after = Read-Box $A 'box1'
      Click-Box $A 'box1'; Type-Keys 'ma '; Start-Sleep -Milliseconds 700
      [ordered]@{ during = $during; after = $after; again = Read-Box $A 'box1' }
    }
    Run-Case "$tag/alt_tab_clause" {
      Prep $A $B; Type-Keys 'nihao,shijie'; Start-Sleep -Milliseconds 500
      $during = Read-Box $A 'box1'; Alt-Tab; Start-Sleep -Milliseconds 1500
      $after = Read-Box $A 'box1'
      Click-Box $A 'box1'; Type-Keys 'ma '; Start-Sleep -Milliseconds 700
      [ordered]@{ during = $during; after = $after; again = Read-Box $A 'box1' }
    }
    Run-Case "$tag/box_switch" {
      Prep $A $B; Type-Keys 'nihao,'; Start-Sleep -Milliseconds 500
      $during = Read-Box $A 'box1'; Click-Box $A 'box2'; Start-Sleep -Milliseconds 1500
      $box1 = Read-Box $A 'box1'; $box2 = Read-Box $A 'box2'
      Type-Keys 'ma '; Start-Sleep -Milliseconds 700
      [ordered]@{ during = $during; box1 = $box1; box2 = $box2; box2_again = Read-Box $A 'box2' }
    }
  }

  # 回归：不开标点暂存时失焦照旧清掉编码；全拼左 Shift 照旧上屏打的字母。
  Set-Config 0 0
  $A, $B = New-Hosts
  Wait-Ready $A $B 'plain'
  Run-Case "plain/baseline" { Prep $A $B; Type-Keys 'nihao '; Start-Sleep -Milliseconds 600; [ordered]@{ box1 = Read-Box $A 'box1' } }
  Run-Case "plain/alt_tab_abort" {
    Prep $A $B; Type-Keys 'nihao'; Start-Sleep -Milliseconds 500
    Alt-Tab; Start-Sleep -Milliseconds 1500
    [ordered]@{ box1 = Read-Box $A 'box1' }
  }
  Run-Case "plain/left_shift" {
    Prep $A $B; Type-Keys 'nihao'; Start-Sleep -Milliseconds 400
    Tap 0xA0; Start-Sleep -Milliseconds 700
    $box1 = Read-Box $A 'box1'
    Tap 0xA0; Start-Sleep -Milliseconds 300
    [ordered]@{ box1 = $box1 }
  }
} catch {
  $results.error = "$_"
  Log "ERROR $_"
} finally {
  try { Stop-Hosts } catch {}
  try {
    Put-Val $K 'NovaLayout' $backup.layout String
    Put-Val $K 'NovaInlineCandidate' $backup.inline DWord
    if (Test-Path $KP) { Put-Val $KP 'pending-punctuation' $backup.pending DWord }
    if ($pluginInstalled) { Remove-Item -Path $pluginDir -Recurse -Force -ErrorAction SilentlyContinue }
    Bump-Gen
    Log "settings restored"
  } catch { Log "restore failed: $_" }
  Save-Results
}
