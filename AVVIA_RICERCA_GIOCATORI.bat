@echo off
setlocal
cd /d "%~dp0"
where py >nul 2>&1
if errorlevel 1 (set "PY=python") else (set "PY=py -3")
set "ROSTER_ARGS="
if not "%~1"=="" goto run
echo.
echo ========================================
echo  RICERCA CLUB E GIOCATORI 2026/27
echo ========================================
echo  1 - EFEM prima, FM per campi mancanti autorizzati
echo  2 - Report copertura EFEM (offline)
echo  0 - Esci
choice /C 120 /N /M "Seleziona [1/2/0]: "
if errorlevel 255 exit /b 1
if errorlevel 3 exit /b 0
if errorlevel 2 goto report
set "ROSTER_ARGS=--efem-first"
goto run
:report
set "ROSTER_ARGS=--efem-report"
:run
%PY% "diagnostica\research_runner.py" GIOCATORI %ROSTER_ARGS% %*
set "RC=%ERRORLEVEL%"
pause
exit /b %RC%
