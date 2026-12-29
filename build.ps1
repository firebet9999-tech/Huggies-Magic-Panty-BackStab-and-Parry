# 필요: Visual Studio 2022 (C++ 데스크톱), Git, CMake, vcpkg(VCPKG_ROOT)
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
function Check { if ($LASTEXITCODE -ne 0) { throw "command failed ($LASTEXITCODE)" } }
if (-not $env:VCPKG_ROOT) { throw "VCPKG_ROOT 환경변수를 설정하세요" }

if (-not (Test-Path extern/CommonLibSSE-NG)) {
    git clone https://github.com/alandtse/CommonLibSSE-NG.git extern/CommonLibSSE-NG; Check
    git -C extern/CommonLibSSE-NG checkout 4ed481641; Check   # 2026-10-13, Address Library v5
    git -C extern/CommonLibSSE-NG submodule update --init --recursive; Check
}
if (-not (Test-Path extern/smf/SKSEMenuFramework.h)) {
    if (-not (Test-Path extern/smf-example)) {
        git clone --depth 1 https://github.com/QTR-Modding/SKSE-Menu-Framework-3-Example.git extern/smf-example; Check
    }
    $h = Get-ChildItem extern/smf-example -Recurse -Filter SKSEMenuFramework.h | Select-Object -First 1
    if (-not $h) { throw "SKSEMenuFramework.h 를 Nexus(120352)에서 받아 extern/smf/ 에 넣으세요" }
    New-Item -ItemType Directory -Force extern/smf | Out-Null
    Copy-Item $h.FullName extern/smf/
}
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
    "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
    -DVCPKG_TARGET_TRIPLET=x64-windows-static-md; Check
cmake --build build --config Release; Check

New-Item -ItemType Directory -Force dist/SKSE/Plugins | Out-Null
Copy-Item build/Release/BackstabRiposte.dll dist/SKSE/Plugins/
Write-Host "완료: dist 폴더를 모드 매니저로 설치하세요"
