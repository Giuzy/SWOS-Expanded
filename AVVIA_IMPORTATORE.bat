@echo off
setlocal EnableExtensions
cd /d "%~dp0"
title SWOS Expanded - Importatore
where py >nul 2>&1
if errorlevel 1 (set "PY=python") else (set "PY=py -3")

:menu
echo.
echo  IMPORTATORE
echo   1  Inserisci uno Stato (tutto in un passaggio, con prova nel gioco)
echo   2  Menu completo dell'importatore (competizioni, rose, club, statistiche)
echo   3  Prova nel gioco uno Stato
echo   4  Prepara stemmi e asset locali
echo   5  Solo i file delle lacune di uno Stato (regole, club, giocatori)
echo   0  Esci
choice /C 123450 /N /M "Scelta: "
if errorlevel 6 exit /b 0
if errorlevel 5 goto lacune
if errorlevel 4 goto asset
if errorlevel 3 goto prova
if errorlevel 2 goto completo
call :stato
if not defined CC goto menu
%PY% "tools\data_compiler\state_insert.py" %CC%
goto fine
:completo
%PY% "diagnostica\research_runner.py" INSERIMENTO
goto fine
:prova
call :stato
if not defined CC goto menu
%PY% "tools\data_compiler\game_check.py" %CC%
goto fine
:lacune
call :stato
if not defined CC goto menu
%PY% "tools\data_compiler\state_insert.py" %CC% --gaps-only
goto fine
:asset
%PY% "tools\data_compiler\local_asset_pack.py" --interactive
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
