$ErrorActionPreference = 'Stop'

foreach ($n in @('HTTP_PROXY','HTTPS_PROXY','ALL_PROXY','http_proxy','https_proxy','all_proxy','NO_PROXY','no_proxy')) {
    Remove-Item Env:\$n -ErrorAction SilentlyContinue
}

$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
$envLines = Invoke-Expression -Command ("cmd.exe /c `"`"$vcvars`" >nul 2>&1 && set`"")
foreach ($line in $envLines) {
    if ($line -match '^([^=]+)=(.*)$') {
        Set-Item -Path "Env:\$($Matches[1])" -Value $Matches[2] -ErrorAction SilentlyContinue
    }
}

Set-Location 'D:\OptiScaler-GenshinPort-HWFlipMeter'
$msbuild = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe'
& $msbuild OptiScaler.sln /t:Build /p:Configuration=Release /p:Platform=x64 /m:4 /v:minimal /nologo
Write-Output "=== ExitCode: $LASTEXITCODE ==="
exit $LASTEXITCODE
