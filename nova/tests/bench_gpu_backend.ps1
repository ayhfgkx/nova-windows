param(
  [string]$NovaRoot = "C:\nova",
  [string]$ModelPath = "C:\Program Files\Nova\nova-1.0.6.2\data\nova_lm\gpt2.gguf",
  [int]$Steps = 100,
  [int]$Branches = 16
)
$ErrorActionPreference = "Stop"

$benchDir = Join-Path $NovaRoot "bench"
$outDir = Join-Path $NovaRoot "nova-windows\output"
$noVkDir = Join-Path $benchDir "no-vk"
New-Item -ItemType Directory -Force -Path $benchDir, $noVkDir | Out-Null

# Locate VS Build Tools vcvarsall.bat
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsDir = & $vswhere -version "[17.0,18.0)" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsDir) { throw "VS 2022 Build Tools not found" }
$vcvars = Join-Path $vsDir "VC\Auxiliary\Build\vcvarsall.bat"

# Compile bench_gpu_backend.exe into C:\nova\bench\ (keeps repo clean)
$srcCpp = Join-Path $NovaRoot "nova-windows\nova\tests\bench_gpu_backend.cpp"
$inc1 = Join-Path $NovaRoot "nova-windows\include"
$inc2 = Join-Path $NovaRoot "src\librime\plugins\nova-lm"
$inc3 = Join-Path $NovaRoot "ggml-install\include"
$libDir = Join-Path $NovaRoot "ggml-install\lib"
$exePath = Join-Path $benchDir "bench_gpu_backend.exe"

Write-Host "== Compiling bench_gpu_backend.exe =="
$compileCmd = "`"$vcvars`" x64 >nul && cl /nologo /std:c++17 /O2 /EHsc /MT /utf-8 /Zc:threadSafeInit- /DNOMINMAX /D_USE_MATH_DEFINES /I`"$inc1`" /I`"$inc2`" /I`"$inc3`" `"$srcCpp`" /Fo`"$benchDir\bench_gpu_backend.obj`" /Fe`"$exePath`" /link /LIBPATH:`"$libDir`" ggml.lib ggml-base.lib psapi.lib advapi32.lib"
cmd /c $compileCmd
if ($LASTEXITCODE -ne 0) { throw "Failed to compile bench_gpu_backend.exe" }

# Stage runtime DLLs into benchDir (with Vulkan) and noVkDir (without Vulkan)
Copy-Item -Force "$outDir\ggml.dll", "$outDir\ggml-base.dll" $benchDir
Copy-Item -Force "$outDir\ggml-cpu-*.dll" $benchDir
if (Test-Path "$outDir\backends\vulkan\ggml-vulkan.dll") {
  New-Item -ItemType Directory -Force -Path "$benchDir\backends\vulkan" | Out-Null
  Copy-Item -Force "$outDir\backends\vulkan\ggml-vulkan.dll" "$benchDir\backends\vulkan\"
}

Copy-Item -Force $exePath $noVkDir
Copy-Item -Force "$outDir\ggml.dll", "$outDir\ggml-base.dll" $noVkDir
Copy-Item -Force "$outDir\ggml-cpu-*.dll" $noVkDir
if (Test-Path "$noVkDir\backends") { Remove-Item -Recurse -Force "$noVkDir\backends" }

function Run-Scenario {
  param(
    [string]$Label,
    [string]$Exe,
    [hashtable]$EnvVars = @{}
  )
  Write-Host "`n--- Scenario: $Label ---"
  $psi = New-Object System.Diagnostics.ProcessStartInfo
  $psi.FileName = $Exe
  $psi.Arguments = "--model `"$ModelPath`" --steps $Steps --branches $Branches --wait-ms 1500"
  $psi.UseShellExecute = $false
  $psi.RedirectStandardOutput = $true
  $psi.RedirectStandardError = $true
  $psi.CreateNoWindow = $true
  # Clear Nova backend env vars so each scenario is isolated
  foreach ($k in @("NOVA_BACKEND","NOVA_GPU_DEVICE","NOVA_EFFECTIVE_BACKEND","NOVA_VULKAN_DLL","NOVA_PRIMARY_GPU","NOVA_RERANKER_GPU","GGML_VK_VISIBLE_DEVICES")) {
    $null = $psi.EnvironmentVariables.Remove($k)
  }
  foreach ($kv in $EnvVars.GetEnumerator()) {
    $psi.EnvironmentVariables[$kv.Key] = [string]$kv.Value
  }

  $proc = [System.Diagnostics.Process]::Start($psi)
  $pidVal = $proc.Id

  $gpuDedMB = 0.0
  $gpuShdMB = 0.0
  while (-not $proc.HasExited) {
    try {
      $dedCounter = Get-Counter "\GPU Process Memory(pid_${pidVal}_*)\Dedicated Usage" -ErrorAction SilentlyContinue
      if ($dedCounter) {
        $v = [math]::Round((($dedCounter.CounterSamples | Measure-Object CookedValue -Sum).Sum / 1MB), 2)
        if ($v -gt $gpuDedMB) { $gpuDedMB = $v }
      }
      $shdCounter = Get-Counter "\GPU Process Memory(pid_${pidVal}_*)\Shared Usage" -ErrorAction SilentlyContinue
      if ($shdCounter) {
        $v = [math]::Round((($shdCounter.CounterSamples | Measure-Object CookedValue -Sum).Sum / 1MB), 2)
        if ($v -gt $gpuShdMB) { $gpuShdMB = $v }
      }
    } catch {}
    Start-Sleep -Milliseconds 350
  }

  $stdout = $proc.StandardOutput.ReadToEnd()
  $stderr = $proc.StandardError.ReadToEnd()
  $proc.WaitForExit()
  if ($proc.ExitCode -ne 0) {
    Write-Host "FAILED rc=$($proc.ExitCode) stderr=$stderr" -ForegroundColor Red
    return $null
  }
  $jsonLine = ($stdout -split "`r?`n" | Where-Object { $_.Trim().StartsWith("{") } | Select-Object -Last 1)
  if (-not $jsonLine) {
    Write-Host "No JSON output. stdout=$stdout stderr=$stderr" -ForegroundColor Red
    return $null
  }
  $obj = $jsonLine | ConvertFrom-Json
  $obj | Add-Member -NotePropertyName scenario -NotePropertyValue $Label -Force
  $obj | Add-Member -NotePropertyName gpu_ded_mb -NotePropertyValue $gpuDedMB -Force
  $obj | Add-Member -NotePropertyName gpu_shd_mb -NotePropertyValue $gpuShdMB -Force
  return $obj
}

$results = @()
$results += Run-Scenario "1_default_cpu" $exePath @{}
$results += Run-Scenario "2a_vulkan_igpu_run1" $exePath @{ NOVA_BACKEND="vulkan"; NOVA_GPU_DEVICE="igpu" }
$results += Run-Scenario "2b_vulkan_igpu_run2" $exePath @{ NOVA_BACKEND="vulkan"; NOVA_GPU_DEVICE="igpu" }
$results += Run-Scenario "3a_vulkan_dgpu_run1" $exePath @{ NOVA_BACKEND="vulkan"; NOVA_GPU_DEVICE="dgpu" }
$results += Run-Scenario "3b_vulkan_dgpu_run2" $exePath @{ NOVA_BACKEND="vulkan"; NOVA_GPU_DEVICE="dgpu" }
$results += Run-Scenario "4_auto_small_gpt2" $exePath @{ NOVA_BACKEND="auto"; NOVA_GPU_DEVICE="igpu" }
$results += Run-Scenario "5_fallback_missing_dll" (Join-Path $noVkDir "bench_gpu_backend.exe") @{ NOVA_BACKEND="vulkan"; NOVA_GPU_DEVICE="igpu" }
$results += Run-Scenario "6_fallback_invalid_dev" $exePath @{ NOVA_BACKEND="vulkan"; NOVA_GPU_DEVICE="99" }

Write-Host "`n=== SUMMARY ==="
$results | Where-Object { $_ -ne $null } | Select-Object `
  scenario, lm_backend, lm_is_gpu, vulkan1_loaded, ggml_vulkan_loaded, fallback_reason, `
  load_ms, first_flush_ms, p50_ms, p90_ms, p99_ms, private_mb, gpu_ded_mb, gpu_shd_mb, checksum, nan_count `
  | Format-Table -AutoSize

$results | Where-Object { $_ -ne $null } | ConvertTo-Json -Depth 4 | Set-Content -Encoding UTF8 (Join-Path $benchDir "results.json")
Write-Host "Saved JSON results to $benchDir\results.json"
