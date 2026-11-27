@echo off
rem Inksplash2 : met a jour le projet depuis GitHub (tes fichiers du jeu, work, cache et Splatoon2 ne sont pas touches),
rem puis relance setup.bat qui ne recompile que ce qui a change.
rem (tout est dans un seul bloc : ce fichier peut etre remplace par la mise a jour pendant qu'il tourne)
setlocal
cd /d "%~dp0"
(
  if not exist "cache\python\python.exe" (
    echo Telechargement de Python portable...
    mkdir cache\python 2>nul
    curl.exe -L --fail -o cache\python.zip https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip || goto :fail
    certutil -hashfile cache\python.zip SHA256 | findstr /i "4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3" >nul || goto :fail
    tar.exe -xf cache\python.zip -C cache\python || goto :fail
  )
  cache\python\python.exe "%~dp0update.py" %* || goto :fail
  echo.
  echo Recompilation de ce qui a change...
  call "%~dp0setup.bat"
  exit /b
)
:fail
echo.
echo La mise a jour a echoue : regarde les messages ci-dessus.
pause
exit /b 1
