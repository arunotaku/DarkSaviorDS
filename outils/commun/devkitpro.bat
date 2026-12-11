@rem Shell msys2 de devkitPro -> MSYS_BASH (construire.bat, installer.bat, ...) : call "...\outils\commun\devkitpro.bat"
@rem Dossier de devkitPro : variable DEVKITPRO si c'est un dossier Windows (ex. setx DEVKITPRO "D:\devkitPro"), sinon C:\devkitPro
@rem (dossier par défaut de l'installateur, qui pose DEVKITPRO=/opt/devkitpro, chemin du shell et non de Windows).
@set "MSYS_BASH="
@if defined DEVKITPRO if exist "%DEVKITPRO%\msys2\usr\bin\bash.exe" set "MSYS_BASH=%DEVKITPRO%\msys2\usr\bin\bash.exe"
@if not defined MSYS_BASH if exist "C:\devkitPro\msys2\usr\bin\bash.exe" set "MSYS_BASH=C:\devkitPro\msys2\usr\bin\bash.exe"
@if not defined MSYS_BASH (
	echo devkitPro introuvable : ni "%DEVKITPRO%" ni C:\devkitPro ne contiennent msys2\usr\bin\bash.exe.
	echo Installer devkitPro ^(README.md^), ou indiquer son dossier une fois : setx DEVKITPRO "X:\chemin\devkitPro"
	echo puis ouvrir une nouvelle fenêtre.
	exit /b 1
)
