@echo off
chcp 65001 >nul
rem Installe Python dans le shell msys2 de devkitPro (nécessaire à ds\construire.bat).
rem À lancer une seule fois, après l'installation de devkitPro (dossier : outils\commun\devkitpro.bat).
call "%~dp0outils\commun\devkitpro.bat" || (pause & exit /b 1)
"%MSYS_BASH%" -lc "pacman -Sy --needed --noconfirm python && python3 --version"
if errorlevel 1 (
	echo.
	echo L'installation a échoué.
) else (
	echo.
	echo Python est installé dans msys2.
)
pause
