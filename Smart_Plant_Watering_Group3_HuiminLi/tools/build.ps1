param([ValidateSet('all','hub','node','pump_test')][string]$Target='all')
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$cli=Join-Path $env:USERPROFILE 'AppData/Local/Microsoft/WinGet/Packages/ArduinoSA.IDE.stable_Microsoft.Winget.Source_8wekyb3d8bbwe/resources/app/lib/backend/resources/arduino-cli.exe'
$config=Join-Path $env:USERPROFILE '.arduinoIDE/arduino-cli.yaml'
if(!(Test-Path -LiteralPath $cli)) {throw 'Installed Arduino CLI not found. See the project handbook.'}
$targets=if($Target -eq 'all') {@('hub','node','pump_test')} else {@($Target)}
foreach($sketch in $targets) {
    $logDir=Join-Path $projectRoot 'build'
    New-Item -ItemType Directory -Force $logDir | Out-Null
    & $cli compile --config-file $config --fqbn 'esp32:esp32:dfrobot_firebeetle2_esp32e' --libraries (Join-Path $projectRoot 'firmware/libraries') --output-dir (Join-Path $logDir $sketch) (Join-Path $projectRoot "firmware/$sketch") 2>&1 | Tee-Object -FilePath (Join-Path $logDir "$sketch-compile.log")
    if($LASTEXITCODE -ne 0) {throw "$sketch compilation failed"}
}
