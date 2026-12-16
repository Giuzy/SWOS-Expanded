@echo off
setlocal EnableExtensions
cd /d "%~dp0"
title SWOS Expanded - Ricerca EFEM e FM
where py >nul 2>&1
if errorlevel 1 (set "PY=python") else (set "PY=py -3")

:menu
echo.
echo  RICERCA SPECIFICA EFEM / FM
echo   1  Club e giocatori EFEM di uno Stato
echo   2  Club e giocatori EFEM di tutti gli Stati
echo   3  Rapporto EFEM di uno Stato
echo   4  Rapporto EFEM di tutti gli Stati
echo   5  Club e giocatori FM di uno Stato
echo   6  Apri i preferiti EFEM e FM (competizioni, club, giocatori dal browser)
echo   0  Esci
choice /C 1234560 /N /M "Scelta: "
if errorlevel 7 exit /b 0
if errorlevel 6 goto preferiti
if errorlevel 5 goto fm
if errorlevel 4 goto rapporti
if errorlevel 3 goto rapporto
if errorlevel 2 goto tutti
%PY% "diagnostica\research_runner.py" GIOCATORI --efem-first --country-menu
goto fine
:tutti
%PY% "diagnostica\research_runner.py" GIOCATORI --efem-first
goto fine
:rapporto
%PY% "diagnostica\research_runner.py" GIOCATORI --efem-report --country-menu
goto fine
:rapporti
%PY% "diagnostica\research_runner.py" GIOCATORI --efem-report
goto fine
:fm
call :stato
if not defined CC goto menu
%PY% "diagnostica\research_runner.py" GIOCATORI --fm-only --country %CC%
goto fine
:preferiti
start "" "%~dp0docs\swos rose"
:fine
echo.
pause
goto menu

:stato
set "CC="
set /p "CC=Sigla dello Stato (es. PAR): "
if not defined CC exit /b 0
echo %CC%| findstr /r /i "^[A-Z][A-Z][A-Z]$" >nul
if errorlevel 1 (
  echo Sigla non valida: servono tre lettere.
  goto stato
)
exit /b 0
