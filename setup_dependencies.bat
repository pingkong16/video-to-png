@echo off
chcp 65001 >nul
setlocal enabledelayedexpansion

echo ============================================
echo  视频转 PNG — 依赖安装脚本
echo  Dependency Setup Script
echo ============================================
echo.

set "FFMPEG_DIR=ffmpeg-master-latest-win64-gpl-shared"

:: Check if DLLs already exist
if exist "%FFMPEG_DIR%\bin\avcodec-62.dll" (
    if exist "%FFMPEG_DIR%\bin\avformat-62.dll" (
        if exist "%FFMPEG_DIR%\bin\avutil-60.dll" (
            echo [√] FFmpeg DLL 文件已存在，跳过下载。
            echo [√] FFmpeg DLLs already exist. Skipping download.
            goto :end
        )
    )
)

echo [!] 未找到 FFmpeg DLL 文件。
echo [!] FFmpeg DLLs not found.
echo.
echo 请从以下地址下载 FFmpeg 共享库：
echo Please download FFmpeg shared build from:
echo.
echo    https://www.gyan.dev/ffmpeg/builds/
echo.
echo 下载 "ffmpeg-release-full-shared.7z" 后:
echo After downloading "ffmpeg-release-full-shared.7z":
echo.
echo    1. 用 7-Zip 解压 / Extract with 7-Zip
echo    2. 将 bin\ 下的所有 .dll 文件复制到:
echo       Copy all .dll files from bin\ to:
echo.
echo       %FFMPEG_DIR%\bin\
echo.
echo    3. 重新运行此脚本验证 / Run this script again to verify
echo.

:: Try to auto-detect if winget is available
where winget >nul 2>&1
if %ERRORLEVEL% EQU 0 (
    echo.
    echo 或者使用 winget 安装 7-Zip:
    echo Or install 7-Zip via winget:
    echo   winget install 7zip.7zip
)

:end
echo.
echo 依赖检查完成 / Dependency check complete.
pause
