$ErrorActionPreference='Stop'
$runtimeRoot=Join-Path $env:ProgramFiles 'WindowsApps'
$runtime=Get-ChildItem -LiteralPath $runtimeRoot -Directory -Filter 'OpenAI.CodexPrimaryRuntime*' -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending | ForEach-Object {Join-Path $_.FullName 'dependencies/python/python.exe'} |
    Where-Object {Test-Path -LiteralPath $_} | Select-Object -First 1
if(!$runtime){
    $python=Get-Command python -ErrorAction SilentlyContinue
    if(!$python){throw 'Python is required for the local cloud setup form.'}
    $runtime=$python.Source
}
& $runtime (Join-Path $PSScriptRoot 'configure_cloud.py')
if($LASTEXITCODE -ne 0){throw 'Cloud settings form failed.'}
