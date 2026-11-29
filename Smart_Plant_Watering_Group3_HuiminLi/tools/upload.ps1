param(
    [Parameter(Mandatory=$true)][ValidateSet('hub','node','pump_test')][string]$Target,
    [Parameter(Mandatory=$true)][ValidatePattern('^COM[0-9]+$')][string]$Port
)
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
& (Join-Path $PSScriptRoot 'build.ps1') -Target $Target
$cli=Join-Path $env:USERPROFILE 'AppData/Local/Microsoft/WinGet/Packages/ArduinoSA.IDE.stable_Microsoft.Winget.Source_8wekyb3d8bbwe/resources/app/lib/backend/resources/arduino-cli.exe'
$config=Join-Path $env:USERPROFILE '.arduinoIDE/arduino-cli.yaml'
& $cli upload --config-file $config --fqbn 'esp32:esp32:dfrobot_firebeetle2_esp32e' --port $Port --input-dir (Join-Path $projectRoot "build/$Target") (Join-Path $projectRoot "firmware/$Target")
if($LASTEXITCODE -ne 0) {throw "$Target upload failed. Check the selected COM port and board boot mode."}
