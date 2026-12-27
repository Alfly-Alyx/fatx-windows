@echo off
rem Essai complet et sans question, sur les fichiers de ce paquet seulement. A lancer en administrateur.
net session >nul 2>&1 || (echo Clic droit, puis Executer en tant qu'administrateur. & pause & exit /b 1)
bcdedit /enum {current} | findstr /i testsigning | findstr /i /c:"Yes" /c:"Oui" >nul || (echo Le mode test n'est pas active : voir LISEZMOI.txt, etape 2. & pause & exit /b 1)
sc query fatxfsd >nul 2>&1 && (echo FATX for Windows est deja installe : revenir a l'instantane, cet essai se fait avant l'installation. & pause & exit /b 1)
if not exist C:\sortie mkdir C:\sortie
xcopy /e /i /y /q "%~dp0programmes" C:\fatx-essai >nul
powershell -NoProfile -ExecutionPolicy Bypass -File C:\fatx-essai\essai.ps1
echo.
echo Termine. Lancer maintenant 2-recueillir.cmd.
pause
