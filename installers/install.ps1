# Atomic Glance installer for Windows.
# Usage: irm https://raw.githubusercontent.com/beast-ofcourse/atomic-glance/main/installers/install.ps1 | iex
# Environment: AG_REPO, AG_VERSION, AG_INSTALL_DIR, AG_RELEASE_BASE_URL, AG_UNINSTALL

param([switch]$Uninstall)

$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

function Fail([string]$Message) {
    Write-Error "atomic-glance: $Message"
    exit 1
}
function Info([string]$Message) { Write-Host "atomic-glance: $Message" }

$Repo = if ($env:AG_REPO) { $env:AG_REPO } else { 'beast-ofcourse/atomic-glance' }
$Version = $env:AG_VERSION
$BaseUrl = $env:AG_RELEASE_BASE_URL
$InstallDir = if ($env:AG_INSTALL_DIR) { $env:AG_INSTALL_DIR } else {
    Join-Path $env:LOCALAPPDATA 'Programs\AtomicGlance'
}
$Manifest = Join-Path $InstallDir 'installed-files.txt'
$AppDataManifest = Join-Path (Join-Path (Split-Path $InstallDir -Parent) 'share\atomic-glance') 'installed-files.txt'

function Remove-UserPathEntry([string]$Target) {
    $current = [Environment]::GetEnvironmentVariable('Path', 'User')
    if (-not $current) { return }
    $parts = $current -split ';' | Where-Object { $_ -and ($_.TrimEnd('\') -ine $Target.TrimEnd('\')) }
    [Environment]::SetEnvironmentVariable('Path', ($parts -join ';'), 'User')
}

if ($Uninstall -or $env:AG_UNINSTALL -eq '1') {
    $manifestPath = if (Test-Path $AppDataManifest) { $AppDataManifest } elseif (Test-Path $Manifest) { $Manifest } else { $null }
    if (-not $manifestPath) { Fail "no installation manifest found; nothing to uninstall" }
    Get-Content -LiteralPath $manifestPath | Where-Object { $_ } | ForEach-Object {
        if (Test-Path -LiteralPath $_ -PathType Leaf) { Remove-Item -LiteralPath $_ -Force }
    }
    $dataRoot = $null
    if ($manifestPath -eq $AppDataManifest) { $dataRoot = Split-Path $manifestPath -Parent }
    $cleanupRoots = @($InstallDir)
    if ($dataRoot) { $cleanupRoots += $dataRoot }
    foreach ($root in $cleanupRoots) {
        if (-not (Test-Path -LiteralPath $root)) { continue }
        Get-ChildItem -LiteralPath $root -Directory -Recurse -Force -ErrorAction SilentlyContinue |
            Sort-Object { $_.FullName.Length } -Descending |
            ForEach-Object {
                if (-not (Get-ChildItem -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue)) {
                    Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue
                }
            }
    }
    if (Test-Path -LiteralPath $manifestPath) { Remove-Item -LiteralPath $manifestPath -Force }
    $installRemains = Test-Path -LiteralPath $InstallDir
    if ($installRemains -and -not (Get-ChildItem -LiteralPath $InstallDir -Force -ErrorAction SilentlyContinue)) {
        Remove-Item -LiteralPath $InstallDir -Force -ErrorAction SilentlyContinue
    }
    if ($dataRoot -and (Test-Path -LiteralPath $dataRoot) -and -not (Get-ChildItem -LiteralPath $dataRoot -Force -ErrorAction SilentlyContinue)) {
        Remove-Item -LiteralPath $dataRoot -Force -ErrorAction SilentlyContinue
        $shareRoot = Split-Path $dataRoot -Parent
        if ((Test-Path -LiteralPath $shareRoot) -and -not (Get-ChildItem -LiteralPath $shareRoot -Force -ErrorAction SilentlyContinue)) {
            Remove-Item -LiteralPath $shareRoot -Force -ErrorAction SilentlyContinue
        }
    }
    Remove-UserPathEntry $InstallDir
    Info "uninstalled Atomic Glance from $InstallDir"
    exit 0
}

function Get-Architecture {
    $arch = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString().ToLowerInvariant()
    switch ($arch) {
        'x64' { return 'x64' }
        'arm64' { return 'arm64' }
        default { Fail "unsupported CPU architecture: $arch" }
    }
}

function Resolve-Version {
    if ($Version) { return }
    if ($BaseUrl) { Fail "AG_VERSION is required when AG_RELEASE_BASE_URL is set" }
    Info "resolving latest release for $Repo"
    $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest" -Headers @{ 'User-Agent' = 'atomic-glance-installer' }
    if (-not $release.tag_name) { Fail 'could not determine latest release version' }
    $script:Version = $release.tag_name -replace '^v', ''
}

$Arch = Get-Architecture
Resolve-Version
$Asset = "atomic-glance-$Version-windows-$Arch.zip"
if (-not $BaseUrl) { $BaseUrl = "https://github.com/$Repo/releases/download/v$Version" }

$Tmp = Join-Path ([IO.Path]::GetTempPath()) ("atomic-glance-install-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $Tmp -Force | Out-Null
try {
    Info "downloading $Asset"
    Invoke-WebRequest -Uri "$BaseUrl/$Asset" -OutFile (Join-Path $Tmp $Asset) -UseBasicParsing
    Invoke-WebRequest -Uri "$BaseUrl/SHA256SUMS.txt" -OutFile (Join-Path $Tmp 'SHA256SUMS.txt') -UseBasicParsing

    $line = Get-Content -LiteralPath (Join-Path $Tmp 'SHA256SUMS.txt') | Where-Object { $_ -match ([regex]::Escape($Asset) + '$') } | Select-Object -First 1
    if (-not $line) { Fail "no checksum entry for $Asset in SHA256SUMS.txt" }
    $expected = ($line -split '\s+')[0].ToLowerInvariant()
    $actual = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $Tmp $Asset)).Hash.ToLowerInvariant()
    if ($actual -ne $expected) { Fail "checksum mismatch for $Asset (expected $expected, got $actual)" }
    Info 'checksum verified'

    $Extract = Join-Path $Tmp 'extract'
    Expand-Archive -LiteralPath (Join-Path $Tmp $Asset) -DestinationPath $Extract -Force
    $Stage = Get-ChildItem -LiteralPath $Extract -Directory | Select-Object -First 1
    if (-not $Stage -or -not (Test-Path (Join-Path $Stage.FullName 'bin'))) { Fail 'archive is missing bin/' }
    & (Join-Path $Stage.FullName 'bin\atomic-glance-cli.exe') version | Out-Null
    if ($LASTEXITCODE -ne 0) { Fail 'release binary failed its startup check on this system' }

    New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null
    $DataDir = Join-Path (Split-Path $InstallDir -Parent) 'share\atomic-glance'
    New-Item -ItemType Directory -Path $DataDir -Force | Out-Null
    $files = New-Object System.Collections.Generic.List[string]

    Get-ChildItem -LiteralPath (Join-Path $Stage.FullName 'bin') -File | ForEach-Object {
        $dest = Join-Path $InstallDir $_.Name
        Copy-Item -LiteralPath $_.FullName -Destination $dest -Force
        $files.Add($dest)
    }
    $startMenuShortcut = Join-Path ([Environment]::GetFolderPath('Programs')) 'Atomic Glance.lnk'
    $shell = New-Object -ComObject WScript.Shell
    $shortcut = $shell.CreateShortcut($startMenuShortcut)
    $shortcut.TargetPath = Join-Path $InstallDir 'atomic-glance.exe'
    $shortcut.WorkingDirectory = $InstallDir
    $shortcut.IconLocation = (Join-Path $InstallDir 'atomic-glance.exe') + ',0'
    $shortcut.Description = 'Fast, keyboard-first PDF reader'
    $shortcut.Save()
    $files.Add($startMenuShortcut)
    $ExtSrc = Join-Path $Stage.FullName 'share\atomic-glance\extensions'
    if (Test-Path $ExtSrc) {
        $ExtDest = Join-Path $DataDir 'extensions'
        New-Item -ItemType Directory -Path $ExtDest -Force | Out-Null
        Copy-Item -Path (Join-Path $ExtSrc '*') -Destination $ExtDest -Recurse -Force
        Get-ChildItem -LiteralPath $ExtDest -File -Recurse | ForEach-Object { $files.Add($_.FullName) }
    }
    foreach ($rel in @('share\glib-2.0', 'share\icons', 'etc\gtk-4.0', 'lib\gdk-pixbuf-2.0')) {
        $src = Join-Path $Stage.FullName $rel
        if (-not (Test-Path -LiteralPath $src)) { continue }
        $dst = Join-Path $InstallDir $rel
        New-Item -ItemType Directory -Path $dst -Force | Out-Null
        Copy-Item -Path (Join-Path $src '*') -Destination $dst -Recurse -Force
        Get-ChildItem -LiteralPath $dst -File -Recurse | ForEach-Object { $files.Add($_.FullName) }
    }
    $Uninstaller = Join-Path $Stage.FullName 'UNINSTALL.ps1'
    if (Test-Path $Uninstaller) {
        $dest = Join-Path $InstallDir 'UNINSTALL.ps1'
        Copy-Item -LiteralPath $Uninstaller -Destination $dest -Force
        $files.Add($dest)
    }
    Set-Content -LiteralPath $AppDataManifest -Value $files -Encoding UTF8

    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    if (($userPath -split ';') -notcontains $InstallDir) {
        $pathParts = @($userPath, $InstallDir) | Where-Object { $_ }
        [Environment]::SetEnvironmentVariable('Path', ($pathParts -join ';'), 'User')
    }

    & (Join-Path $InstallDir 'atomic-glance-cli.exe') version | Out-Null
    if ($LASTEXITCODE -ne 0) { Fail 'installed CLI failed its version check; run the installer in a new terminal or verify Windows UCRT support' }

    Info "installed Atomic Glance $Version to $InstallDir"
    Info 'restart your terminal to pick up the updated PATH, or run & "$env:LOCALAPPDATA\Programs\AtomicGlance\atomic-glance.exe"'
    Info "uninstall with: `$env:AG_UNINSTALL='1'; irm https://raw.githubusercontent.com/$Repo/main/installers/install.ps1 | iex"
}
finally {
    Remove-Item -LiteralPath $Tmp -Recurse -Force -ErrorAction SilentlyContinue
}
