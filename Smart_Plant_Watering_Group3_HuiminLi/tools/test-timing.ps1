$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$testBuild=Join-Path $projectRoot 'work/timing-tests'
New-Item -ItemType Directory -Force $testBuild | Out-Null
$vsEnvironment='C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/Auxiliary/Build/vcvars64.bat'
$include=Join-Path $projectRoot 'firmware/libraries/PlantCommon/src'
$test=Join-Path $projectRoot 'tests/timing_tests.cpp'
$runner=Join-Path $testBuild 'run.cmd'
@"
@echo off
call "$vsEnvironment" >nul
if errorlevel 1 exit /b 1
cl /nologo /EHsc /W4 /std:c++17 /I"$include" "$test" /Fe:"$testBuild\timing_tests.exe" /Fo"$testBuild\\"
if errorlevel 1 exit /b 1
"$testBuild\timing_tests.exe"
"@ | Set-Content -LiteralPath $runner -Encoding ascii
& cmd.exe /c $runner
if($LASTEXITCODE -ne 0) {throw 'Timing tests failed'}
