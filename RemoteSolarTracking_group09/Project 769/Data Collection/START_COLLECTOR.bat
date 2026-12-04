@echo off
title Edge Impulse Dual Data Collector - Project 769
echo ==================================================================
echo   Starting Local Offline Web Collector...
echo ==================================================================

REM 1. Try standard 'python' in PATH
where python >nul 2>nul
if %ERRORLEVEL% EQU 0 (
    python "%~dp0edge_impulse_collector.py"
    goto :end
)

REM 2. Try Windows Python Launcher 'py'
where py >nul 2>nul
if %ERRORLEVEL% EQU 0 (
    py "%~dp0edge_impulse_collector.py"
    goto :end
)

REM 3. Search common user AppData Python 3 installations (works on any Windows account)
for /d %%D in ("%LOCALAPPDATA%\Programs\Python\Python3*") do (
    if exist "%%D\python.exe" (
        "%%D\python.exe" "%~dp0edge_impulse_collector.py"
        goto :end
    )
)

echo ERROR: Python 3 was not found on this laptop. Please install Python 3.
:end
pause
