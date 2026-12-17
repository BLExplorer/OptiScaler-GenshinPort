param(
    [Parameter(Mandatory = $true)][string]$Label,
    [int]$Seconds = 45,
    [string]$ProcessName = "YuanShen.exe",
    [string]$OutDir = (Join-Path $PSScriptRoot "..\..\metrics")
)

# Captures one PresentMon 2.x CSV of the running game, for an A/B of the
# "Disable HW Flip Metering" checkbox. Run from an elevated PowerShell.

$ErrorActionPreference = "Stop"

$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw "PresentMon needs ETW access: start PowerShell as administrator and run this again."
}

$exe = Join-Path $PSScriptRoot "..\PresentMon-2.6.1-x64.exe"
if (-not (Test-Path $exe)) { throw "PresentMon not found at $exe" }

$proc = Get-Process -Name ([IO.Path]::GetFileNameWithoutExtension($ProcessName)) -ErrorAction SilentlyContinue
if (-not $proc) { throw "$ProcessName is not running: enter the game first." }

if (-not (Test-Path $OutDir)) { New-Item -ItemType Directory -Path $OutDir | Out-Null }
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$out = Join-Path (Resolve-Path $OutDir) ("{0}_{1}.csv" -f $Label, $stamp)

Write-Host "[capture] $ProcessName for $Seconds s -> $out"
Write-Host "[capture] move the mouse / turn the camera for the whole window if you can"

& $exe --process_name $ProcessName --output_file $out --timed $Seconds --terminate_after_timed --no_console_stats
if ($LASTEXITCODE -ne 0) { throw "PresentMon exited with $LASTEXITCODE" }
if (-not (Test-Path $out)) { throw "PresentMon finished but $out was not written" }

Write-Host "[capture] done: $out"
Write-Host "[next] python `"$(Join-Path $PSScriptRoot 'summarize.py')`" `"$out`""
