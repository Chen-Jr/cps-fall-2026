$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
& (Join-Path $PSScriptRoot 'test-control.ps1')
& (Join-Path $PSScriptRoot 'test-node-guard.ps1')
& (Join-Path $PSScriptRoot 'test-fir.ps1')
& (Join-Path $PSScriptRoot 'test-timing.ps1')
& (Join-Path $PSScriptRoot 'test-task-stats.ps1')
$nodeRuntime=Join-Path $env:USERPROFILE '.cache/codex-runtimes/codex-primary-runtime/dependencies/node/bin/node.exe'
if(!(Test-Path -LiteralPath $nodeRuntime)) {throw 'Bundled Node runtime not found. No runtime was installed.'}
& $nodeRuntime (Join-Path $projectRoot 'tests/dashboard_tests.cjs')
if($LASTEXITCODE -ne 0) {throw 'Dashboard tests failed'}
$pythonRuntime=Join-Path $env:USERPROFILE '.cache/codex-runtimes/codex-primary-runtime/dependencies/python/python.exe'
if(!(Test-Path -LiteralPath $pythonRuntime)) {throw 'Bundled Python runtime not found. No runtime was installed.'}
& $pythonRuntime (Join-Path $projectRoot 'tests/provision_tests.py')
if($LASTEXITCODE -ne 0) {throw 'Provisioning tests failed'}
