@rem Dossiers hors de git (README.md, « Dossiers ») : call "...\outils\commun\chemins.bat". Équivalent de chemins.py.
@rem Dossier partagé (DARK_SAVIOR, sinon parent du dépôt quand son jeu\ contient l'image) ; sinon tout dans le dépôt (jeu\, extrait\).
@for %%I in ("%~dp0..\..") do @set "DS_RACINE=%%~fI"
@set "IMAGE_US=Dark Savior (USA) (Track 1).bin"
@if not defined DARK_SAVIOR for %%I in ("%~dp0..\..\..") do @if exist "%%~fI\jeu\%IMAGE_US%" set "DARK_SAVIOR=%%~fI"
@if defined DARK_SAVIOR (set "EXTRAIT=%DARK_SAVIOR%\decompilation\extrait") else (set "DARK_SAVIOR=%DS_RACINE%" & set "EXTRAIT=%DS_RACINE%\extrait")
@set "JEU=%DARK_SAVIOR%\jeu"
@set "DISQUE_US=%DARK_SAVIOR%\jeu\%IMAGE_US%"
@set "CUE_US=%DARK_SAVIOR%\jeu\Dark Savior (USA).cue"
@set "DUMPS=%DARK_SAVIOR%\dumps"
@set "SAVES=%DARK_SAVIOR%\saves"
@set "ISO_AR=%DARK_SAVIOR%\iso_action_replay"
@set "ISO_NOHSS=%DARK_SAVIOR%\iso_noHSS"
@set "GHIDRA=%DARK_SAVIOR%\decompilation\ghidra"
@set "CHEATS=%DARK_SAVIOR%\decompilation\outils\cheats.xml"
