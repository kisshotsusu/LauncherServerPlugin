@echo off
setlocal
chcp 65001 >nul
cd /d "%~dp0"

set "SCRIPT=%~dp0Install\Build-Installer.ps1"
if not exist "%SCRIPT%" (
    echo [ERROR] 未找到安装程序构建脚本: %SCRIPT%
    pause
    exit /b 1
)

echo ============================================
echo  CloudUpdate Launcher Installer Build
echo ============================================
echo 输出路径: %~dp0Install\CloudUpdateLauncher-Setup.exe
echo.

powershell -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT%" %*
set "EXIT_CODE=%ERRORLEVEL%"

echo.
if not "%EXIT_CODE%"=="0" (
    echo [ERROR] 安装程序创建失败，退出码: %EXIT_CODE%
    pause
    exit /b %EXIT_CODE%
)

echo [OK] 安装程序已生成: %~dp0Install\CloudUpdateLauncher-Setup.exe
pause
exit /b 0
