@echo off
setlocal EnableExtensions EnableDelayedExpansion
chcp 936 >nul
cd /d "%~dp0"
title OptiScaler 原神安装

echo ============================================================
echo   OptiScaler GenshinFG v1.3 一键安装
echo   目标代理: dbghelp.dll    配置文件: OptiScaler.ini
echo ============================================================
echo.
echo 请选择显卡类型，脚本会应用对应的 OptiScaler.ini 预设:
echo.
echo   [1] AMD / Intel 显卡 (A/I 卡)
echo       超分 FSR4  Dx11Upscaler = ffx_12  +  FSR-FG 帧生成
echo.
echo   [2] NVIDIA 显卡 (N 卡，RTX 推荐)
echo       超分 DLSS  Dx11Upscaler = dlss    +  FSR-FG 帧生成
echo.
set "GPU="
if /i "%~1"=="ai" set "GPU=AI"
if /i "%~1"=="a" set "GPU=AI"
if /i "%~1"=="nvidia" set "GPU=NVIDIA"
if /i "%~1"=="n" set "GPU=NVIDIA"
if defined GPU goto :selected

:ask
set "SEL="
set /p "SEL=请输入 1 或 2，直接回车默认 1: "
if not defined SEL set "SEL=1"
if "%SEL%"=="1" set "GPU=AI" & goto :selected
if "%SEL%"=="2" set "GPU=NVIDIA" & goto :selected
echo 输入无效，请重新输入。
goto :ask

:selected
set "PRESET=presets\OptiScaler_AI.ini"
if "%GPU%"=="NVIDIA" set "PRESET=presets\OptiScaler_NVIDIA.ini"
if not exist "%PRESET%" goto :bad_pack
if not exist "OptiScaler.dll" if not exist "dbghelp.dll" goto :bad_pack

set "TS="
for /f "usebackq delims=" %%I in (`powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss"`) do set "TS=%%I"
if not defined TS set "TS=backup"

echo.
if exist "OptiScaler.ini" (
  echo 备份现有 OptiScaler.ini 为 OptiScaler.ini.bak-%TS%
  copy /Y "OptiScaler.ini" "OptiScaler.ini.bak-%TS%" >nul 2>&1
)
echo 应用配置: %PRESET% -^> OptiScaler.ini
copy /Y "%PRESET%" "OptiScaler.ini" >nul
if errorlevel 1 goto :ini_fail

if "%GPU%"=="NVIDIA" goto :nv_check
goto :install_proxy

:nv_check
if exist "OptiScaler\nvngx_dlss.dll" (
  echo DLSS 运行时 OK: OptiScaler\nvngx_dlss.dll
) else (
  echo WARNING: 找不到 OptiScaler\nvngx_dlss.dll，DLSS 超分将不可用。
)
goto :install_proxy

:install_proxy
if not exist "OptiScaler.dll" goto :only_ini
if exist "dbghelp.dll" (
  echo 备份现有 dbghelp.dll 为 dbghelp.dll.bak-%TS%
  copy /Y "dbghelp.dll" "dbghelp.dll.bak-%TS%" >nul 2>&1
  if errorlevel 1 echo WARNING: dbghelp.dll 备份失败，继续安装。
)
echo 安装代理: OptiScaler.dll -^> dbghelp.dll
move /Y "OptiScaler.dll" "dbghelp.dll" >nul 2>&1
if errorlevel 1 goto :proxy_fail
goto :done

:only_ini
echo 未找到 OptiScaler.dll，但已有 dbghelp.dll，跳过代理安装，仅更新配置。
goto :done

:bad_pack
echo ERROR: 缺少安装文件，请先把压缩包内全部文件解压到原神游戏目录
echo        与 YuanShen.exe 同级，再运行本脚本。
echo 缺少: %PRESET% 或 OptiScaler.dll
pause
exit /b 1

:ini_fail
echo ERROR: 无法写入 OptiScaler.ini，请确认游戏已关闭且目录可写。
pause
exit /b 1

:proxy_fail
echo ERROR: 无法生成 dbghelp.dll，请先关闭游戏及其它占用文件的程序后重试。
pause
exit /b 1

:done
echo.
if "%GPU%"=="NVIDIA" (
  echo 完成: 已应用 NVIDIA N 卡配置，超分 DLSS + 帧生成 FSR-FG。
) else (
  echo 完成: 已应用 AMD/Intel A/I 卡配置，超分 FSR4 + 帧生成 FSR-FG。
)
echo 启动游戏后按 Insert 打开菜单；以后可在菜单或 OptiScaler.ini 中调整。
echo 如需切换显卡预设: 重新运行本脚本选择另一项即可。
echo.
pause
exit /b 0
