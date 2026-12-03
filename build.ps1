[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',
    [switch]$Run
)

$ErrorActionPreference = 'Stop'
$cmake = (Get-Command cmake.exe -CommandType Application -ErrorAction SilentlyContinue |
    Select-Object -First 1).Source

if (!$cmake) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $cmakePath = 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
        $cmake = & $vswhere -latest -products '*' -version '[17.0,18.0)' -find $cmakePath |
            Select-Object -First 1
    }
}

if (!$cmake) {
    throw 'CMake was not found. Install it or enable the C++ CMake tools in Visual Studio 2022.'
}

$buildDirectory = Join-Path $PSScriptRoot 'build'
& $cmake -S $PSScriptRoot -B $buildDirectory -G 'Visual Studio 17 2022' -A x64
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $cmake --build $buildDirectory --config $Configuration --target rogue -- /m:1 /nr:false
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$game = Join-Path (Join-Path $buildDirectory $Configuration) 'rogue.exe'
Write-Host "Built $game"
if ($Run) {
    Start-Process -FilePath $game -WorkingDirectory $PSScriptRoot
}
