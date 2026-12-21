# 星语 #45 失焦实测用的小窗口（nova/tests/test-pending-focus.sh 调用）：WPF 文本框原生走 TSF，
# 和记事本、浏览器一样会触发失焦（KeyEventSink::OnSetFocus）和切换文档（ThreadMgr::OnSetFocus）两条路径。
# 每个框的 AutomationId 是 box1、box2……，测试脚本用 UI Automation 读写。
# 窗口显示后把本进程的输入法切到星语（简体中文 profile），在 -Ready 文件里写下结果。
param([string]$Title, [int]$Boxes = 2, [int]$Left = 80, [string]$Ready)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationFramework, PresentationCore, WindowsBase
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
[ComImport, Guid("71C6E74C-0F28-11D8-A82A-00065B84435C"),
 InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface ITfInputProcessorProfileMgr {
  [PreserveSig] int ActivateProfile(uint dwProfileType, ushort langid, ref Guid clsid,
                                    ref Guid guidProfile, IntPtr hkl, uint dwFlags);
}
public static class NovaTip {
  // WeaselTSF/Globals.cpp 的 c_clsidTextService、c_guidProfile；0x0804 简体中文。
  public static int Activate() {
    var t = Type.GetTypeFromCLSID(new Guid("33C53A50-F456-4884-B049-85FD643ECFED"));
    var mgr = (ITfInputProcessorProfileMgr)Activator.CreateInstance(t);
    var clsid = new Guid("8477793C-C788-4092-AFBC-3644BF64CD59");
    var profile = new Guid("36A80C32-CAED-4456-B3F6-389069E5CE01");
    const uint TF_PROFILETYPE_INPUTPROCESSOR = 1, TF_IPPMF_FORPROCESS = 0x10000000;
    return mgr.ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, 0x0804, ref clsid, ref profile,
                               IntPtr.Zero, TF_IPPMF_FORPROCESS);
  }
}
"@

$w = New-Object System.Windows.Window
$w.Title = $Title
$w.Width = 460
$w.Height = 90 + 56 * $Boxes
$w.WindowStartupLocation = 'Manual'
$w.Left = $Left
$w.Top = 120
$panel = New-Object System.Windows.Controls.StackPanel
$script:boxList = @()
for ($i = 1; $i -le $Boxes; $i++) {
  $tb = New-Object System.Windows.Controls.TextBox
  $tb.FontSize = 18
  $tb.Height = 36
  $tb.Margin = New-Object System.Windows.Thickness(10)
  [System.Windows.Automation.AutomationProperties]::SetAutomationId($tb, "box$i")
  $panel.Children.Add($tb) | Out-Null
  $script:boxList += $tb
}
$w.Content = $panel
$w.Add_ContentRendered({
  $script:boxList[0].Focus() | Out-Null
  $w.Dispatcher.BeginInvoke([Action]{
    $hr = 0
    try { $hr = [NovaTip]::Activate() } catch { $hr = -1 }
    Set-Content -Path $Ready -Value ("hr=0x{0:X8}" -f $hr) -Encoding ASCII
  }, [System.Windows.Threading.DispatcherPriority]::ApplicationIdle) | Out-Null
})
$w.ShowDialog() | Out-Null
