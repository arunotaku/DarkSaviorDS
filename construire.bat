@echo off
chcp 65001 >nul
rem Construit la ROM : ds\DarkSaviorDS.nds. « construire.bat public » : sans les extras locaux (avant une publication).
rem Glisser une image du disque (.cue) sur ce fichier : elle devient le disque de la construction, retenue dans ds\.disque
rem (USA d'origine, ou ISO traduite / patchee a partir du disque USA). Supprimer ds\.disque : retour a l'image USA de jeu\.
call "%~dp0outils\commun\devkitpro.bat" || (pause & exit /b 1)
"%MSYS_BASH%" -l "%~dp0ds\construire.sh" %*
pause
