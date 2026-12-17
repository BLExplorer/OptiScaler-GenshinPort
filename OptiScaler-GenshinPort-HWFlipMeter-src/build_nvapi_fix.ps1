$ErrorActionPreference = 'Continue'

# Clean duplicate proxy env vars (case-insensitive duplicates crash MSBuild)
$names = @('HTTP_PROXY','HTTPS_PROXY','ALL_PROXY','http_proxy','https_proxy','all_proxy','NO_PROXY','no_proxy')
foreach ($n in $names) { Remove-Item Env:\$n -ErrorAction SilentlyContinue }

$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
$msbuild = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe'
$sln = 'D:\OptiScaler-master\OptiScaler.sln'

# Import VC environment
$envLines = cmd /c "`"$vcvars`" >nul 2>&1 && set"
foreach ($line in $envLines) {
    if ($line -match '^([^=]+)=(.*)$') {
        Set-Item -Path "Env:\$($Matches[1])" -Value $Matches[2] -ErrorAction SilentlyContinue
    }
}

Write-Host "=== Building (clean source + NvAPI_SYS_GetLogicalGPUs fix) ==="
& $msbuild $sln /t:Build /p:Configuration=Release /p:Platform=x64 /m:4 /v:minimal /nologo
Write-Host "=== ExitCode: $LASTEXITCODE ==="
