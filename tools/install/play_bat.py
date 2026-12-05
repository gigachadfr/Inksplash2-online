"""Play.bat of the old Windows layout (windows\\setup.bat -> windows\\Splatoon2\\Play.bat). __SERVER__ and __LANG__ are
filled in by setup.py. Installs made by the launcher start the game from the launcher instead."""

PLAY_BAT = r'''@echo off
rem Splatoon 2 (Inksplash2). Sauvegardes et journaux : %APPDATA%\Inksplash2
setlocal
cd /d "%~dp0"
set "ST=%APPDATA%\Inksplash2"
if not exist "%ST%\userdata" mkdir "%ST%\userdata"
set "INKSPLASH_IMG=%~dp0data\img"
set "INKSPLASH_ROMFS=%~dp0data\romfs"
set "INKSPLASH_AOC_DIR=%~dp0data\aoc"
set "INKSPLASH_USERDATA=%ST%\userdata"
if not defined INKSPLASH_LANG set "INKSPLASH_LANG=__LANG__"
set INKSPLASH_LIFT_ALL=1
set INKSPLASH_NVN_INT=0=53
set INKSPLASH_FPS=0
set INKSPLASH_AUX=bypass
set INKSPLASH_SHADOW_SCALE=1
set LARECOMP_SYNC_SHADERS=persistent
set LARECOMP_OCCLUSION=real
rem options personnelles : %APPDATA%\Inksplash2\options.txt, une ligne NOM=valeur par option (# = commentaire) ;
rem elles remplacent les reglages ci-dessus (ex. LARECOMP_NO_GPL=1)
if exist "%ST%\options.txt" for /f "usebackq eol=# tokens=1,* delims==" %%a in ("%ST%\options.txt") do set "%%a=%%b"
rem mise a jour : si GitHub a une version plus recente que celle installee, proposer update.bat (dans une autre fenetre :
rem il reecrit ce fichier) ; GitHub injoignable ou INKSPLASH_NO_UPDATE_CHECK=1 : le jeu demarre directement
set "PY=%~dp0..\cache\python\python.exe"
if not defined INKSPLASH_NO_UPDATE_CHECK if exist "%PY%" if exist "%~dp0..\update.py" if exist "%~dp0..\update.bat" (
  "%PY%" -I "%~dp0..\update.py" --check
  if errorlevel 10 (
    choice /c ON /n /m "Installer la mise a jour maintenant ? [O/N] "
    if not errorlevel 2 (
      echo La mise a jour s'ouvre dans une autre fenetre : relance Play.bat quand elle est terminee.
      start "Inksplash2 - mise a jour" "%~dp0..\update.bat"
      exit /b 0
    )
  )
)
rem en ligne : serveur Inksplash2 (connexion Discord dans le navigateur la premiere fois) ; SERVER= (vide) pour jouer hors ligne
if not defined SERVER set "SERVER=__SERVER__"
if not "%SERVER%"=="" (
  "%~dp0inksplash2-login.exe" -server %SERVER% -state "%ST%\online" && (
    for /f "usebackq tokens=1,* delims==" %%a in ("%ST%\online\online.env") do set "%%a=%%b"
    set "INKSPLASH_ACCOUNT_FILE=%ST%\online\account.txt"
    set "INKSPLASH_BCAT_DIR=%ST%\online\bcat"
  ) || echo Connexion au serveur impossible : le jeu demarre hors ligne.
)
rem logo de l'ecran titre pendant les festivals speciaux (le jeu n'a que celui d'Halloween) : une copie de l'ecran titre
rem par type de festival, faite depuis tes fichiers du jeu (refaite seulement si besoin) ; le jeu prend celle du festival en cours
if exist "%PY%" if exist "%~dp0..\..\tools\patch\title_logo.py" (
  "%PY%" -I "%~dp0..\..\tools\patch\title_logo.py" build "%~dp0data\romfs" "%ST%\titlelogo" && set "INKSPLASH_TITLELOGO_DIR=%ST%\titlelogo"
)
rem un journal de plus d'1 Go (ancienne version sans limite) est supprime ; les suites (.more) du lancement d'avant aussi
for %%F in ("%ST%\splat2*.log") do if %%~zF GEQ 1000000000 del /q "%%~fF"
del /q "%ST%\splat2.more*.log" "%ST%\splat2.short.log" 2>nul
if exist "%ST%\splat2.log" move /y "%ST%\splat2.log" "%ST%\splat2.prev.log" >nul
echo Journal : %ST%\splat2.log
"%~dp0inksplash2.exe" > "%ST%\splat2.log" 2>&1
set "CODE=%ERRORLEVEL%"
rem resume court du journal (quelques dizaines de Ko) : c'est lui qu'il faut envoyer
set "PY=%~dp0..\cache\python\python.exe"
if exist "%PY%" if exist "%~dp0logsum.py" "%PY%" -I "%~dp0logsum.py" "%ST%\splat2.log" "%ST%\splat2.more.prev.log" "%ST%\splat2.more.log" -o "%ST%\splat2.short.log"
set "SEND=%ST%\splat2.short.log"
if not exist "%SEND%" set "SEND=%ST%\splat2.log"
echo.
echo En cas de probleme, envoie ce fichier : %SEND%
rem un crash se voit aussi dans le journal : un code de sortie 0 malgre un crash (tester 2026-12-03) fermait la fenetre
if "%CODE%"=="0" findstr /l /c:"[crash] " "%ST%\splat2.log" "%ST%\splat2.more.log" >nul 2>&1 && set "CODE=crash"
if "%CODE%"=="0" goto :eof
echo.
echo Le jeu s'est arrete avec une erreur ^(code %CODE%^).
rem rapport de crash : le resume et le journal (sa fin, 8 Mo au plus) envoyes au serveur, si le joueur est d'accord
if "%SERVER%"=="" goto :nosend
if not exist "%ST%\online\credential" goto :nosend
choice /c ON /n /m "Envoyer le rapport de crash au serveur Inksplash2 ? [O/N] "
if errorlevel 2 goto :nosend
"%~dp0inksplash2-login.exe" -server %SERVER% -state "%ST%\online" -report "%ST%\splat2.short.log" -report "%ST%\splat2.log" && (
  echo Rapport envoye, merci !
  pause
  goto :eof
)
echo L'envoi a echoue.
:nosend
echo Envoie ce fichier pour le debogage : %SEND%
echo ^(le journal complet splat2.log seulement si on te le demande^)
explorer /select,"%SEND%"
pause
'''
