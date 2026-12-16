@echo off
setlocal
cd /d "%~dp0"
where py >nul 2>&1
if errorlevel 1 (set "PY=python") else (set "PY=py -3")
%PY% "tools\data_compiler\state_insert.py" %*
set "RC=%ERRORLEVEL%"
pause
exit /b %RC%
