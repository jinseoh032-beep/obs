$ErrorActionPreference = "Stop"

$obsRoot = "C:\Program Files\obs-studio"
$pluginRoot = Join-Path $PSScriptRoot "release\Release\church-audio-effects"
$dll = Join-Path $pluginRoot "bin\64bit\church-broadcast-master.dll"

if (-not (Test-Path $dll)) {
    throw "빌드된 DLL을 찾을 수 없습니다: $dll"
}
if (-not (Test-Path $obsRoot)) {
    throw "OBS Studio 설치 폴더를 찾을 수 없습니다: $obsRoot"
}

$pluginDir = Join-Path $obsRoot "obs-plugins\64bit"
$localeDir = Join-Path $obsRoot "data\obs-plugins\church-broadcast-master\locale"

New-Item -ItemType Directory -Force -Path $pluginDir | Out-Null
New-Item -ItemType Directory -Force -Path $localeDir | Out-Null

Copy-Item -Force $dll (Join-Path $pluginDir "church-broadcast-master.dll")
Copy-Item -Recurse -Force `
    (Join-Path $pluginRoot "data\locale\*") `
    $localeDir
Remove-Item -Force `
    (Join-Path $pluginDir "church-audio-effects.dll") `
    -ErrorAction SilentlyContinue

Write-Host "설치 완료: OBS Studio를 재시작하세요."
