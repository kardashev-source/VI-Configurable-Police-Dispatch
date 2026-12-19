param(
    [Parameter(Mandatory=$true)]
    [string]$ViseSdkRoot
)
$ErrorActionPreference = 'Stop'
$build = Join-Path $PSScriptRoot 'build'
cmake -S $PSScriptRoot -B $build -A x64 "-DVISE_SDK_ROOT=$ViseSdkRoot"
cmake --build $build --config Release
Write-Host "Built plugin output: $build\modules\Release\police_response_time.asi"
