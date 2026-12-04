[CmdletBinding()]
param([string]$MakeNsis)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$MakeNsis) {
    $command = Get-Command makensis.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    $candidates = @(
        $command.Source
        (Join-Path $env:LOCALAPPDATA 'CloudUpdateBuild\NSIS\3.13\makensis.exe')
        (Join-Path ${env:ProgramFiles(x86)} 'NSIS\makensis.exe')
        (Join-Path $env:ProgramFiles 'NSIS\makensis.exe')
    )
    $MakeNsis = $candidates | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } | Select-Object -First 1
}
if (!$MakeNsis) {
    throw 'NSIS 3 is required. Install it from https://nsis.sourceforge.io/Download or pass -MakeNsis with the path to makensis.exe.'
}
$MakeNsis = (Resolve-Path -LiteralPath $MakeNsis).Path
$versionHeader = Get-Content -LiteralPath (Join-Path $project 'src\Config.h') -Raw
$versionMatch = [regex]::Match($versionHeader, '(?m)^#define\s+CLOUD_LAUNCHER_VERSION\s+"([0-9]+\.[0-9]+\.[0-9]+)"')
if (!$versionMatch.Success) { throw 'Could not read the launcher version from src\Config.h.' }
$version = $versionMatch.Groups[1].Value

$tempRoot = (Get-Item -LiteralPath $env:TEMP).FullName
$workName = 'cloud-update-installer-' + [Guid]::NewGuid().ToString('N')
$workDir = Join-Path $tempRoot $workName
$buildDir = Join-Path $workDir 'build'
$payload = Join-Path $workDir 'payload'
$payloadUi = Join-Path $payload 'ui'
$payloadBackground = Join-Path $payload 'Background'
$stagedSetup = Join-Path $workDir 'CloudUpdateLauncher-Setup.exe'
$setup = Join-Path $PSScriptRoot 'CloudUpdateLauncher-Setup.exe'

try {
    New-Item -ItemType Directory -Path $buildDir,(Join-Path $buildDir 'ui'),$payloadUi,$payloadBackground | Out-Null
    foreach ($item in 'build.bat','Launcher.rc','resource.h','src','third_party') {
        Copy-Item -LiteralPath (Join-Path $project $item) -Destination $buildDir -Recurse
    }
    Copy-Item -LiteralPath (Join-Path $project 'ui\launcher.ico') -Destination (Join-Path $buildDir 'ui')

    Push-Location -LiteralPath $buildDir
    try {
        & cmd.exe /d /c 'build.bat --nopause < NUL'
        if ($LASTEXITCODE -ne 0) { throw "Launcher compilation failed (exit code $LASTEXITCODE)." }
    } finally {
        Pop-Location
    }

    foreach ($item in 'Launcher.exe','SelfUpdater.exe') {
        Copy-Item -LiteralPath (Join-Path $buildDir $item) -Destination $payload
    }
    foreach ($item in 'index.html','style.css','app.js','Main.png','game-icon.png','launcher.ico') {
        Copy-Item -LiteralPath (Join-Path $project "ui\$item") -Destination $payloadUi
    }
    foreach ($item in 'launcher_config.json','runtime_version.json','background_version.json') {
        Copy-Item -LiteralPath (Join-Path $project "app\$item") -Destination $payload
    }
    $frames = Get-ChildItem -LiteralPath (Join-Path $project 'app\Background') -Filter '*.png' -File
    foreach ($frame in $frames) {
        Copy-Item -LiteralPath $frame.FullName -Destination $payloadBackground
    }

    $uninstallInclude = Join-Path $workDir 'UninstallFiles.nsh'
    Get-ChildItem -LiteralPath $payload -Recurse -File |
        Where-Object { $_.FullName -ne (Join-Path $payload 'launcher_config.json') } |
        ForEach-Object {
            $relative = $_.FullName.Substring($payload.Length + 1)
            $escaped = $relative.Replace('$', '$$')
            '  Delete "$INSTDIR\{0}"' -f $escaped
        } | Set-Content -LiteralPath $uninstallInclude -Encoding utf8

    & $MakeNsis /V3 "/DPAYLOAD=$payload" "/DSETUP_EXE=$stagedSetup" "/DPRODUCT_VERSION=$version" "/DUNINSTALL_INCLUDE=$uninstallInclude" (Join-Path $PSScriptRoot 'LauncherInstaller.nsi')
    if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $stagedSetup -PathType Leaf)) {
        throw "Installer compilation failed (exit code $LASTEXITCODE)."
    }
    Copy-Item -LiteralPath $stagedSetup -Destination $setup -Force
    Get-Item -LiteralPath $setup
} finally {
    $resolvedWork = Resolve-Path -LiteralPath $workDir -ErrorAction SilentlyContinue
    if ($resolvedWork -and (Split-Path -Parent $resolvedWork.Path) -eq $tempRoot -and (Split-Path -Leaf $resolvedWork.Path) -eq $workName) {
        Remove-Item -LiteralPath $resolvedWork.Path -Recurse -Force
    }
}
