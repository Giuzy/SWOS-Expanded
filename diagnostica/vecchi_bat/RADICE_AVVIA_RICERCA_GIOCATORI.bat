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
echo  1 - Ricerca EFEM/FM - tutti gli Stati
echo  2 - Ricerca EFEM/FM - scegli uno Stato
echo  3 - Report copertura EFEM mondiale (offline)
echo  4 - Report copertura EFEM per Stato (offline)
echo  0 - Esci
choice /C 12340 /N /M "Seleziona [1/2/3/4/0]: "
if errorlevel 255 exit /b 1
if errorlevel 5 exit /b 0
if errorlevel 4 goto report_country
if errorlevel 3 goto report
if errorlevel 2 goto research_country
if not errorlevel 1 exit /b 0
set "ROSTER_ARGS=--efem-first"
goto run
:research_country
set "ROSTER_ARGS=--efem-first --country-menu"
goto run
:report_country
set "ROSTER_ARGS=--efem-report --country-menu"
goto run
:report
set "ROSTER_ARGS=--efem-report"
:run
%PY% "diagnostica\research_runner.py" GIOCATORI %ROSTER_ARGS% %*
set "RC=%ERRORLEVEL%"
pause
exit /b %RC%
