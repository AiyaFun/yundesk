@echo off
rem YunDesk one-click installer for Windows.
rem Put this file in the same folder as yundesk-win-*.exe (and yundesk_root.crt)
rem and double-click it. The installer fails ("Error writing temporary file")
rem when it runs from some non-ASCII folders such as a Chinese-named user's
rem Downloads, so this script copies it to a plain ASCII folder, gives it an
rem ASCII TEMP, runs it there as administrator, then cleans up.
setlocal EnableExtensions EnableDelayedExpansion
chcp 65001 >nul

rem ---- 1. Re-launch as administrator if needed ----
net session >nul 2>&1
if errorlevel 1 (
    echo 正在请求管理员权限……
    powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

set "SRC_DIR=%~dp0"
cd /d "%SystemDrive%\"

rem ---- 2. Find the newest installer next to this script ----
set "INSTALLER="
for /f "delims=" %%F in ('dir /b /o:d "%SRC_DIR%yundesk-win-*.exe" 2^>nul') do set "INSTALLER=%SRC_DIR%%%F"
if not defined INSTALLER (
    echo [错误] 没在这个文件夹里找到 yundesk-win-*.exe 安装包。
    echo        请把本脚本和安装包放在同一个文件夹，再双击运行。
    goto :fail
)
echo 安装包：!INSTALLER!

rem ---- 3. Copy everything to a plain ASCII work folder ----
set "WORK=%SystemDrive%\YunDeskSetup"
if exist "!WORK!" rd /s /q "!WORK!" >nul 2>&1
mkdir "!WORK!\tmp" >nul 2>&1
copy /y "!INSTALLER!" "!WORK!\yundesk-setup.exe" >nul
if errorlevel 1 (
    echo [错误] 无法把安装包复制到 !WORK!，可能被杀毒软件拦截。
    goto :fail
)
if exist "%SRC_DIR%yundesk_root.crt" copy /y "%SRC_DIR%yundesk_root.crt" "!WORK!\yundesk_root.crt" >nul
rem Remove the "downloaded from the internet" mark so Windows does not block it.
powershell -NoProfile -ExecutionPolicy Bypass -Command "Unblock-File -LiteralPath '!WORK!\yundesk-setup.exe'" >nul 2>&1
echo 工作目录：!WORK!

set "TEMP=!WORK!\tmp"
set "TMP=!WORK!\tmp"

rem ---- 4. Run the installer and wait for it ----
echo 正在启动安装程序……
start "" /wait /d "!WORK!" "!WORK!\yundesk-setup.exe"
set "RC=!errorlevel!"
if not "!RC!"=="0" (
    echo [提示] 安装程序退出码 !RC!（取消安装也会是非 0）。
    goto :cleanup_fail
)

rem ---- 5. Trust the server root CA (the installer also does this) ----
if exist "!WORK!\yundesk_root.crt" (
    certutil -f -addstore Root "!WORK!\yundesk_root.crt" >nul 2>&1
    if errorlevel 1 (
        echo [提示] 导入服务器根证书失败，连接时可能提示证书无效。
    ) else (
        echo 已导入服务器根证书。
    )
)

cd /d "%SystemDrive%\"
rd /s /q "!WORK!" >nul 2>&1
echo.
echo 安装完成。
timeout /t 5 >nul
exit /b 0

:cleanup_fail
cd /d "%SystemDrive%\"
rd /s /q "!WORK!" >nul 2>&1
:fail
echo.
echo 按任意键关闭窗口……
pause >nul
exit /b 1
