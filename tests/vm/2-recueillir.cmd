@echo off
rem Rassemble les resultats dans un ZIP sur le Bureau. Aucun envoi.
net session >nul 2>&1 || (echo Clic droit, puis Executer en tant qu'administrateur. & pause & exit /b 1)
set D=%TEMP%\openfatx-resultats
rmdir /s /q "%D%" 2>nul & mkdir "%D%"
copy /y C:\sortie\*.txt "%D%" >nul 2>&1
copy /y C:\sortie\driver.log* "%D%" >nul 2>&1
xcopy /e /i /y /q "%SystemRoot%\Logs\OpenFATX" "%D%\journal" >nul 2>&1
xcopy /i /y /q "%SystemRoot%\Minidump" "%D%\minidump" >nul 2>&1
ver > "%D%\windows.txt" & sc query openfatx >> "%D%\windows.txt" 2>&1 & sc query fatxvol >> "%D%\windows.txt" 2>&1
powershell -NoProfile -Command "Compress-Archive -Force -Path $env:TEMP\openfatx-resultats\* -DestinationPath ([Environment]::GetFolderPath('Desktop') + '\openfatx-resultats.zip')"
echo openfatx-resultats.zip est sur le Bureau.
if exist "%SystemRoot%\MEMORY.DMP" echo Un vidage complet existe aussi : %SystemRoot%\MEMORY.DMP. Le garder, il peut etre demande.
pause
