# Use Git for Windows explicitly. Windows' bash.exe can otherwise start WSL
# and scan every SDK dependency across the Windows filesystem boundary.
$ErrorActionPreference = 'Stop'
$git = Get-Command git.exe -ErrorAction SilentlyContinue
$candidates = @(
    if ($git) { Join-Path (Split-Path (Split-Path $git.Source)) 'bin\bash.exe' }
    "$env:ProgramFiles\Git\bin\bash.exe"
    "$env:LOCALAPPDATA\Programs\Git\bin\bash.exe"
)
$gitBash = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
if (-not $gitBash) { throw 'Install Git for Windows to run build.ps1.' }

& $gitBash (Join-Path $PSScriptRoot 'build.sh') @args
exit $LASTEXITCODE
