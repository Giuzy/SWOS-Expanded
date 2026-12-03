@echo off
setlocal
cd /d "%~dp0"
where py >nul 2>&1
if errorlevel 1 (set "PY=python") else (set "PY=py -3")
set "ROSTER_ARGS="
if not "%~1"=="" goto run
echo.
echo ========================================
echo  RICERCA CLUB E GIOCATORI
echo ========================================
echo  1 - Ricerca completa (tutte le fonti)
echo  2 - SOLO FM (club e giocatori)
echo  0 - Esci
echo.
choice /C 120 /N /M "Seleziona [1/2/0]: "
if errorlevel 255 exit /b 1
if errorlevel 3 exit /b 0
if errorlevel 2 goto fm_only
if errorlevel 1 goto run
exit /b 0
:fm_only
set "ROSTER_ARGS=--fm-only"
:run
%PY% "diagnostica\research_runner.py" GIOCATORI %ROSTER_ARGS% %*
set "RC=%ERRORLEVEL%"
pause
exit /b %RC%
