param(
    [string]$Zig = (Join-Path $PSScriptRoot '..\.build-tools\zig-x86_64-windows-0.14.1\zig.exe'),
    [string]$Output = (Join-Path $PSScriptRoot 'ThemeSwitch.exe')
)
$ErrorActionPreference = 'Stop'
$Zig = (Resolve-Path -LiteralPath $Zig).Path
$outDir = Join-Path $PSScriptRoot 'build'
if (!(Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Path $outDir | Out-Null }
$resource = Join-Path $outDir 'app.res'
$sourceDir = Join-Path $PSScriptRoot 'src'
# Keep temporary files and compiler caches local to this build, not the OS profile.
$savedEnv = @{}
$locations = @{ TEMP = 'temp'; TMP = 'temp'; ZIG_GLOBAL_CACHE_DIR = 'zig-global-cache'; ZIG_LOCAL_CACHE_DIR = 'zig-local-cache' }
foreach ($name in $locations.Keys) {
    $savedEnv[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
    $directory = Join-Path $outDir $locations[$name]
    if (!(Test-Path -LiteralPath $directory)) { New-Item -ItemType Directory -Path $directory | Out-Null }
    [Environment]::SetEnvironmentVariable($name, $directory, 'Process')
}
Push-Location -LiteralPath $sourceDir
try {
    & $Zig rc '/c65001' '/fo' $resource 'app.rc'
    if ($LASTEXITCODE -ne 0) { throw "Resource compilation failed: $LASTEXITCODE" }
    & $Zig c++ -target x86_64-windows-gnu -std=c++17 -Os -DNDEBUG `
        -DWINVER=0x0a00 -Wall -Wextra -Wpedantic -municode -static -s `
        'main.cpp' $resource -o $Output -luser32 -lshell32 -ladvapi32 -lgdi32 `
        '-Wl,--subsystem,windows' '-Wl,--dynamicbase' '-Wl,--nxcompat' '-Wl,--high-entropy-va'
    if ($LASTEXITCODE -ne 0) { throw "C++ compilation failed: $LASTEXITCODE" }
} finally {
    Pop-Location
    foreach ($name in $savedEnv.Keys) { [Environment]::SetEnvironmentVariable($name, $savedEnv[$name], 'Process') }
}
Get-Item -LiteralPath $Output | Select-Object FullName, Length, LastWriteTime
Get-FileHash -LiteralPath $Output -Algorithm SHA256
