@echo off
setlocal DisableDelayedExpansion
chcp 65001 >nul
set "PYTHONUTF8=1"
set "PYTHONIOENCODING=utf-8"
set "NR_PY="
for /d %%D in ("%LOCALAPPDATA%\Programs\Python\Python3*" "%ProgramFiles%\Python3*") do if exist "%%~fD\python.exe" set "NR_PY=%%~fD\python.exe"
if defined NR_PY goto ready
if exist "%SystemRoot%\py.exe" (
  "%SystemRoot%\py.exe" -3 -c "import sys;sys.exit(sys.version_info<(3,8))" >nul 2>&1
  if not errorlevel 1 goto pylauncher
)
where.exe python.exe >nul 2>&1
if errorlevel 1 goto missing
python.exe -c "import sys;sys.exit(sys.version_info<(3,8))" >nul 2>&1
if errorlevel 1 goto missing
set "NR_PY=python.exe"
:ready
"%NR_PY%" -I -B -u -X utf8 "%~dp0install.py" uninstall %*
goto result
:pylauncher
"%SystemRoot%\py.exe" -3 -I -B -u -X utf8 "%~dp0install.py" uninstall %*
:result
set "RC=%errorlevel%"
goto done
:missing
echo 未找到 Python 3.8 或更高版本。请从 python.org 安装 Windows 版 Python 3，再重新运行。
set "RC=2"
:done
if "%~1"=="" echo 按任意键退出。
if "%~1"=="" pause >nul
exit /b %RC%
