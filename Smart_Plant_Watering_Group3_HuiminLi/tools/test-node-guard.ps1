$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$testBuild = Join-Path $projectRoot 'work/node-guard-tests'
New-Item -ItemType Directory -Force $testBuild | Out-Null
$vsEnvironment = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
if (!(Test-Path -LiteralPath $vsEnvironment)) { throw 'MSVC Build Tools environment was not found. No compiler was installed.' }
$include = Join-Path $projectRoot 'firmware/libraries/PlantCommon/src'
$test = Join-Path $projectRoot 'tests/node_guard_tests.cpp'
$source = Join-Path $include 'PlantControl.cpp'
$runner = Join-Path $testBuild 'run-tests.cmd'
@"
@echo off
call "$vsEnvironment" >nul
if errorlevel 1 exit /b 1
cl /nologo /EHsc /W4 /std:c++17 /I"$include" "$test" "$source" /Fe:"$testBuild\node_guard_tests.exe" /Fo"$testBuild\\"
if errorlevel 1 exit /b 1
"$testBuild\node_guard_tests.exe"
"@ | Set-Content -LiteralPath $runner -Encoding ascii
& cmd.exe /c $runner
if ($LASTEXITCODE -ne 0) { throw "Node admission tests failed with exit code $LASTEXITCODE" }
