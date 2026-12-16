@echo off
setlocal EnableExtensions
cd /d "%~dp0"
title SWOS Expanded - Ricerca generale (tutte le fonti)
where py >nul 2>&1
if errorlevel 1 (set "PY=python") else (set "PY=py -3")

:menu
echo.
echo  RICERCA GENERALE - TUTTE LE FONTI
echo   1  Club e giocatori
echo   2  Regole e dati delle competizioni
echo   3  Archivi GitHub delle competizioni
echo   4  Statistiche EA
echo   0  Esci
choice /C 12340 /N /M "Scelta: "
if errorlevel 5 exit /b 0
if errorlevel 4 goto ea
if errorlevel 3 goto archivi
if errorlevel 2 goto regole
set "M=GIOCATORI"
goto paese
:regole
set "M=COMPETIZIONI"
:paese
call :stato
if defined CC (
  %PY% "diagnostica\research_runner.py" %M% --country %CC%
) else (
  %PY% "diagnostica\research_runner.py" %M%
)
goto fine
:ea
%PY% "diagnostica\research_runner.py" STATS_EA
goto fine
:archivi
set "TOOL=%CD%\tools\competition_research"
set "VENV_PY=%TOOL%\.venv\Scripts\python.exe"
if not exist "%VENV_PY%" %PY% -m venv "%TOOL%\.venv"
if not exist "%VENV_PY%" (
  echo Ambiente Python non creato: installare Python 3.12.
  goto fine
)
"%VENV_PY%" -m pip --disable-pip-version-check install -q -r "%TOOL%\requirements.txt"
if errorlevel 1 (
  echo Dipendenze non installate: controllare la connessione.
  goto fine
)
"%VENV_PY%" -u "%TOOL%\research.py"
:fine
echo.
pause
goto menu

:stato
set "CC="
set /p "CC=Sigla dello Stato (es. PAR), Invio = tutti: "
if not defined CC exit /b 0
echo %CC%| findstr /r /i "^[A-Z][A-Z][A-Z]$" >nul
if errorlevel 1 (
  echo Sigla non valida: servono tre lettere.
  goto stato
)
exit /b 0
