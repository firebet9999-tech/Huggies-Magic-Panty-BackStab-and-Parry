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
New-Item -ItemType Directory -Force extern/smf | Out-Null
Invoke-WebRequest -UseBasicParsing -OutFile extern/smf/SKSEMenuFramework.h `
    https://raw.githubusercontent.com/QTR-Modding/SKSE-Menu-Framework-3/master/resources/SKSEMenuFramework.h
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
    "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
    -DVCPKG_TARGET_TRIPLET=x64-windows-static-md; Check
cmake --build build --config Release; Check

New-Item -ItemType Directory -Force dist/SKSE/Plugins | Out-Null
# 예전 이름의 파일이 저장소에 남아 있어도 결과물에 섞이지 않게
Remove-Item dist/SKSE/Plugins/BackstabRiposte.* -ErrorAction SilentlyContinue
if (-not (Test-Path dist/SKSE/Plugins/HMPCombat.ini)) { throw "dist/SKSE/Plugins/HMPCombat.ini 가 없습니다" }
Copy-Item build/Release/HMPCombat.dll dist/SKSE/Plugins/
Write-Host "완료: dist 폴더를 모드 매니저로 설치하세요"
