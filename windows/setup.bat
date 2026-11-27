@echo off
rem Inksplash2 : installation de Splatoon 2 pour Windows (a partir de TON jeu : prod.keys + fichiers .nsp dans le dossier "game")
setlocal
cd /d "%~dp0"
if not exist "cache\python\python.exe" (
  echo Telechargement de Python portable...
  mkdir cache\python 2>nul
  curl.exe -L --fail -o cache\python.zip https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip || goto :fail
  certutil -hashfile cache\python.zip SHA256 | findstr /i "4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3" >nul || (echo Python : empreinte SHA-256 incorrecte & goto :fail)
  tar.exe -xf cache\python.zip -C cache\python || goto :fail
)
cache\python\python.exe "%~dp0setup.py" %* || goto :fail
echo.
echo Termine. Lance le jeu avec Splatoon2\Play.bat
pause
exit /b 0
:fail
echo.
echo L'installation a echoue : regarde les messages ci-dessus (et cache\setup.log).
pause
exit /b 1
