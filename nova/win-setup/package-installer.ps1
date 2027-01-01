[CmdletBinding()]
param(
    [string]$Version = $env:NOVA_VERSION,
    [string]$ViVersion = $env:NOVA_VI_VERSION,
    [string]$MakeNsis = "${env:ProgramFiles(x86)}/NSIS/makensis.exe",
    [string]$SevenZip = "$env:ProgramFiles/7-Zip/7z.exe"
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if ($Version -notmatch '^1[.]0[.]6[.]([0-9]{1,5})(?:-beta[.][0-9]+)?-letter-cursor$') {
    throw 'Expected a 1.0.6.x[-beta.n]-letter-cursor package version.'
}
$numericVersion = "1.0.6.$($Matches[1])"
if ($ViVersion -ne $numericVersion -or [int]$Matches[1] -gt 65535) {
    throw 'Windows version must match the numeric four-part package version (revision <= 65535).'
}
if (!$env:NOVA_ROOT) { throw 'NOVA_ROOT is required' }
$repo = (Resolve-Path "$PSScriptRoot/../..").Path
$root = (Resolve-Path $env:NOVA_ROOT).Path
$output = Join-Path $repo 'output'
$logs = Join-Path $root 'logs'
New-Item -ItemType Directory -Force $logs | Out-Null
Start-Transcript -Path "$logs/package.log" -Force
function Get-Commit([string]$Directory) {
    $commit = & git -C $Directory rev-parse HEAD
    if ($LASTEXITCODE -ne 0) { throw "Cannot read source commit: $Directory" }
    return "$commit".Trim()
}
function Get-Digest([string]$Path) {
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}
try {
    $sharedCommit = Get-Commit "$root/nova-macos"
    if ($sharedCommit -ne '091dcb48053c08644b1d92abebbbdfa137b2f938') { throw 'Unpinned shared sources' }
    $sourceCommit = Get-Commit $repo
    if ($env:GITHUB_SHA -and $sourceCommit -ne $env:GITHUB_SHA) { throw 'Build source does not match selected workflow revision' }
    $receiptPath = Join-Path $output 'navigation-runtime-source.json'
    if (!(Test-Path -LiteralPath $receiptPath -PathType Leaf)) { throw 'Prepare the verified navigation runtime first' }
    if ($env:REUSE_BUILD_RUN_ID) {
        $runtimeSource = Get-Content -LiteralPath $receiptPath -Raw | ConvertFrom-Json
        $runtimePatch = Join-Path $repo 'nova/patches/shared-windows-runtime.patch'
        if ($runtimeSource.shared.commit -cne $sharedCommit) { throw 'Reused runtime receipt has a different shared source pin' }
        if ($runtimeSource.shared.patch_sha256 -cne (Get-Digest $runtimePatch)) { throw 'Reused runtime receipt has a different shared patch' }
        if ($runtimeSource.staging_script_sha256 -cne (Get-Digest "$PSScriptRoot/stage_navigation_runtime.py")) { throw 'Reused runtime receipt has a different staging script' }
    } else {
        $runtimeSource = & python -B -I "$PSScriptRoot/stage_navigation_runtime.py" --shared "$root/nova-macos" --data "$output/nova-data" --patch "$repo/nova/patches/shared-windows-runtime.patch"
        if ($LASTEXITCODE -ne 0) { throw 'Navigation runtime no longer matches its build inputs' }
        $runtimeSource = $runtimeSource | ConvertFrom-Json
    }
    $dataSource = Get-Content -LiteralPath "$logs/data-source.json" -Raw | ConvertFrom-Json
    if (($dataSource.runtime | ConvertTo-Json -Depth 12 -Compress) -cne ($runtimeSource | ConvertTo-Json -Depth 12 -Compress)) {
        throw 'Static data provenance differs from the verified navigation runtime'
    }
    $weaselConfig = Join-Path $output 'nova-data/weasel.yaml'
    if ($dataSource.weasel_config_sha256 -cne (Get-Digest $weaselConfig)) {
        throw 'Staged weasel.yaml differs from its recorded build source'
    }
    $pluginSourceRepo = Join-Path $root 'nova-plugins'
    $pluginSourceCommit = Get-Commit $pluginSourceRepo
    if ($env:NOVA_PLUGINS_COMMIT -and $pluginSourceCommit -cne $env:NOVA_PLUGINS_COMMIT) { throw 'Bundled plugin checkout does not match its pinned source commit' }
    $pluginSourceRoot = Join-Path $pluginSourceRepo 'plugins'
    $pluginDestRoot = Join-Path $output 'nova-data/plugins'
    if (!(Test-Path -LiteralPath $pluginDestRoot -PathType Container)) { throw 'Static plugin directory is missing' }
    $bundledPluginIds = @('keymap-letter-cursor', 'aux-code-hint')
    $pluginVersionOverrides = [ordered]@{ 'keymap-letter-cursor' = 'v99.0.1'; 'aux-code-hint' = 'v99.0.1' }
    foreach ($id in $bundledPluginIds) {
        $pluginSource = Join-Path $pluginSourceRoot $id
        $pluginDest = Join-Path $pluginDestRoot $id
        if (!(Test-Path -LiteralPath $pluginSource -PathType Container)) { throw "Missing pinned bundled plugin source: $id" }
        if (Test-Path -LiteralPath $pluginDest) { throw "Static data already contains plugin source: $id" }
        foreach ($entry in Get-ChildItem -LiteralPath $pluginSource -Recurse -Force) {
            if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Bundled plugin source contains a link: $($entry.FullName)" }
        }
        $manifest = Get-Content -LiteralPath (Join-Path $pluginSource 'manifest.yaml') -Raw -Encoding utf8
        if ($manifest -notmatch "(?m)^id:\s*$([regex]::Escape($id))\s*$") { throw "Bundled plugin manifest ID mismatch: $id" }
        New-Item -ItemType Directory -Path $pluginDest | Out-Null
        foreach ($entry in Get-ChildItem -LiteralPath $pluginSource -Force) {
            Copy-Item -LiteralPath $entry.FullName -Destination $pluginDest -Recurse
        }
        $manifestPath = Join-Path $pluginDest 'manifest.yaml'
        $manifestText = Get-Content -LiteralPath $manifestPath -Raw -Encoding utf8
        $updatedManifest = [regex]::Replace($manifestText, '(?m)^version:\s*.*$', "version: $($pluginVersionOverrides[$id])", 1)
        if ($updatedManifest -ceq $manifestText) { throw "Bundled plugin version field not found: $id" }
        Set-Content -LiteralPath $manifestPath -Value $updatedManifest -Encoding utf8
        & python -X utf8 -B -I (Join-Path $pluginSourceRepo 'scripts/novaplugin.py') check $pluginDest
        if ($LASTEXITCODE -ne 0) { throw "Bundled plugin version override failed validation: $id" }
    }
    $rimeDeployer = Join-Path $output 'rime_deployer.exe'
    if (!(Test-Path -LiteralPath $rimeDeployer -PathType Leaf)) {
        $rimeDeployerSource = Join-Path $root 'src/librime/dist/bin/rime_deployer.exe'
        if (!(Test-Path -LiteralPath $rimeDeployerSource -PathType Leaf)) { throw 'Prebuilt rime_deployer.exe is missing' }
        Copy-Item -LiteralPath $rimeDeployerSource -Destination $rimeDeployer -Force
    }
    Copy-Item -LiteralPath "$repo/LICENSE.txt" -Destination "$output/LICENSE.txt" -Force
    Copy-Item -LiteralPath "$repo/WeaselSetup/WeaselLanguageProfile.ps1" -Destination "$output/WeaselLanguageProfile.ps1" -Force

    $cpuBackends = @(Get-ChildItem -LiteralPath $output -Filter 'ggml-cpu-*.dll' -File -Name | Sort-Object)
    if (!$cpuBackends.Count) { throw 'Missing ggml CPU backends' }
    $binaries = @('weasel.dll', 'weaselx64.dll', 'NovaServer.exe', 'WeaselDeployer.exe', 'NovaPlugins.exe', 'WeaselSetup.exe', 'rime.dll', 'rime_deployer.exe', 'ggml.dll', 'ggml-base.dll') + $cpuBackends
    foreach ($name in $binaries + @('start_service.bat', 'stop_service.bat', 'WeaselLanguageProfile.ps1', 'LICENSE.txt')) {
        $file = Get-Item -LiteralPath (Join-Path $output $name)
        if ($file.PSIsContainer -or $file.Length -eq 0) { throw "Missing package input: $name" }
    }
    if (!(Test-Path -LiteralPath "$output/nova-data/build/nova_wx.table.bin" -PathType Leaf)) { throw 'Prepare static Nova data first' }
    if (!(Test-Path -LiteralPath $MakeNsis -PathType Leaf)) { throw "NSIS compiler not found: $MakeNsis" }
    $archives = Join-Path $output 'archives'
    New-Item -ItemType Directory -Force $archives | Out-Null
    $installerName = "Nova-$Version-installer.exe"
    $installDirVersion = $Version
    if ($env:GITHUB_REF_NAME -and $env:GITHUB_REF_NAME.StartsWith('sync/upstream/')) {
        $releaseVersion = $env:GITHUB_REF_NAME.Substring('sync/upstream/'.Length).TrimStart('v')
        $installerName = "Nova-$releaseVersion-letter-cursor-installer.exe"
        $installDirVersion = "$releaseVersion-letter-cursor"
    }
    $installer = Join-Path $archives $installerName
    if (Test-Path -LiteralPath $installer) { throw "Installer output already exists: $installer" }
    Push-Location $output
    try {
        & $MakeNsis /V3 -INPUTCHARSET UTF8 "/DNOVA_VERSION=$Version" "/DNOVA_VI_VERSION=$ViVersion" "/DNOVA_INSTALL_DIR_VERSION=$installDirVersion" nova.nsi
        if ($LASTEXITCODE -ne 0) { throw 'Nova NSIS compilation failed' }
    } finally { Pop-Location }
    if (!(Test-Path -LiteralPath $installer -PathType Leaf)) { throw "NSIS did not produce the expected installer: $installer" }
    if ($env:GITHUB_ENV) {
        Add-Content -LiteralPath $env:GITHUB_ENV -Value "NOVA_INSTALLER_ASSET_NAME=$installerName" -Encoding utf8
        Add-Content -LiteralPath $env:GITHUB_ENV -Value "NOVA_INSTALL_DIR_VERSION=$installDirVersion" -Encoding utf8
    }
    $info = (Get-Item -LiteralPath $installer).VersionInfo
    # Derive the expected four-part version from $ViVersion instead of hardcoding
    # it, so a version bump only has to change one place.
    $versionParts = @($ViVersion -split '\.')
    if ($versionParts.Count -ne 4) { throw "Expected a four-part version, got $ViVersion" }
    $expectedParts = @(0, 0, 0, 0)
    for ($part = 0; $part -lt 4; $part++) {
        $parsed = 0
        if (![int]::TryParse($versionParts[$part], [ref]$parsed)) {
            throw "Expected a numeric four-part version, got $ViVersion"
        }
        $expectedParts[$part] = $parsed
    }
    if ($info.FileMajorPart -ne $expectedParts[0] -or
        $info.FileMinorPart -ne $expectedParts[1] -or
        $info.FileBuildPart -ne $expectedParts[2] -or
        $info.FilePrivatePart -ne $expectedParts[3]) {
        throw "Installer does not carry the expected four-part Windows version ($ViVersion)"
    }
    # Verify raw NSIS names before extraction: 7-Zip would silently rename AUX.tsv.
    $inventory = & $SevenZip l -slt $installer
    if ($LASTEXITCODE -ne 0) { throw 'Cannot inventory built installer' }
    $inventory | Set-Content -Encoding utf8 "$logs/installer-inventory.txt"
    if ($inventory -match '^Path = (?:.*[\\/])?NovaKeyHookHost[.]exe$') {
        throw 'Built installer contains the retired hook helper'
    }
    $dataEntries = @($inventory | Where-Object { $_ -match '^Path = data[\\/]' })
    if ($dataEntries.Count -eq 0) { throw 'Built installer contains no static data' }
    foreach ($entry in $dataEntries) {
        foreach ($part in $entry.Substring(7) -split '[\\/]') {
            if ($part -match '^(?i:CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])(?:[.]|$)') {
                throw "Installer still contains a reserved Win32 filename: $entry"
            }
        }
    }
    $verification = Join-Path $root 'installer-verification'
    if (Test-Path -LiteralPath $verification) { throw 'Installer verification directory already exists; use a fresh build' }
    & $SevenZip x -y -bd "-o$verification" $installer 'data/*'
    if ($LASTEXITCODE -ne 0) { throw 'Built installer data extraction failed' }
    & python -I "$PSScriptRoot/normalize_data.py" "$verification/data" --check
    if ($LASTEXITCODE -ne 0) { throw 'Built installer data validation failed' }
    $packedFiles = @(Get-ChildItem -LiteralPath "$verification/data" -Recurse -File)
    $stagedFiles = @(Get-ChildItem -LiteralPath "$output/nova-data" -Recurse -File)
    if ($packedFiles.Count -ne $stagedFiles.Count) { throw 'Installer data file count differs from staging' }
    foreach ($file in $stagedFiles) {
        $relative = [IO.Path]::GetRelativePath("$output/nova-data", $file.FullName)
        $packed = Join-Path "$verification/data" $relative
        if ((Get-Digest $file.FullName) -ne (Get-Digest $packed)) { throw "Installer data bytes differ: $relative" }
    }
    $versions = [ordered]@{}
    foreach ($line in Get-Content -LiteralPath "$PSScriptRoot/versions.bat") {
        if ($line -match '^set "([^=]+)=(.*)"$') { $versions[$Matches[1]] = $Matches[2] }
    }
    $dependencyPins = [ordered]@{
        'ggml' = 'GGML_SHA'
        'librime' = 'LIBRIME_SHA'
        'librime-lua' = 'LUA_SHA'
        'librime-lua/thirdparty' = 'LUA_THIRDPARTY_SHA'
        'librime-octagram' = 'OCTAGRAM_SHA'
    }
    $dependencies = [ordered]@{}
    foreach ($name in $dependencyPins.Keys) {
        $sha = $versions[$dependencyPins[$name]]
        if ($sha -notmatch '^[0-9a-f]{40}$') { throw "Invalid pinned dependency SHA: $name" }
        $dependencies[$name] = $sha
    }
    $dataFiles = @(Get-ChildItem -LiteralPath "$output/nova-data" -File -Recurse | Sort-Object FullName | ForEach-Object {
        [ordered]@{
            path = [IO.Path]::GetRelativePath("$output/nova-data", $_.FullName).Replace('\', '/')
            bytes = $_.Length
            sha256 = Get-Digest $_.FullName
        }
    })
    $binaryFiles = @($binaries | ForEach-Object {
        [ordered]@{ path = $_; sha256 = Get-Digest (Join-Path $output $_) }
    })
    $sources = [ordered]@{
        product = 'Nova fork installer with letter-jump and aux-code-hint'
        version = $Version
        install_dir_version = $installDirVersion
        windows_vi_version = $ViVersion
        repository = $env:GITHUB_REPOSITORY
        source_commit = $sourceCommit
        source_ref = $env:GITHUB_REF
        workflow_run = "https://github.com/$env:GITHUB_REPOSITORY/actions/runs/$env:GITHUB_RUN_ID"
        shared_sources = [ordered]@{ repository = 'nova-ime/nova-macos'; commit = $sharedCommit }
        dependency_commits = $dependencies
        dependency_contract = $versions
        dependency_contract_sha256 = Get-Digest "$PSScriptRoot/versions.bat"
        static_data_source = $dataSource
        packaging_script_sha256 = Get-Digest $PSCommandPath
        nsis_script_sha256 = Get-Digest "$output/nova.nsi"
        nsis_compiler = (Get-Item -LiteralPath $MakeNsis).VersionInfo.FileVersion
        plugin_source_repository = $env:NOVA_PLUGINS_REPOSITORY
        plugin_source_commit = $pluginSourceCommit
        bundled_plugin_ids = $bundledPluginIds
        bundled_plugin_versions = $pluginVersionOverrides
        letter_cursor_plugin_bundled = $true
        aux_code_hint_plugin_bundled = $true
        plugin_distribution = 'plugin source trees bundled in installer data/plugins; no separate release assets'
        native_binaries = $binaryFiles
        data_files = $dataFiles
        installer = [ordered]@{ filename = (Split-Path $installer -Leaf); sha256 = Get-Digest $installer }
        validation = @('letter navigation C++ regression', 'installer data Python regression', 'real Rime letter-jump and aux-code-hint integration regression', 'four-part installer PE version checked', 'raw NSIS data paths contain no reserved Win32 device names', 'all bundled plugin and static data files match staged SHA256 values')
        built_at_utc = [DateTime]::UtcNow.ToString('o')
    }
    $manifest = Join-Path $archives 'BUILD-SOURCES.json'
    $sources | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $manifest -Encoding utf8
    @($installer, $manifest) | ForEach-Object {
        "$(Get-Digest $_)  $(Split-Path $_ -Leaf)"
    } | Set-Content -LiteralPath "$archives/SHA256SUMS" -Encoding ascii
    Write-Host "Fork installer ready: $installer"
} finally {
    Stop-Transcript
}
