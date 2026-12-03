# The House of the Dead III — Android Evolved

Port en desarrollo de **The House of the Dead III (PC, 2005)** a Android ARM64 por **recompilación estática** del ejecutable original con [PCRecomp](https://github.com/sp00nznet/pcrecomp): sin Wine, sin Box64, sin emulación de Windows.

**Estado:** la APK (ARM64) corre el juego recompilado en un Galaxy S25 Ultra y se juega con el táctil: vídeos, menús en 3D, el capítulo 0 con zombis, disparos y HUD. Falta comprobar el sonido de oído, las manchas verdes de los vídeos y probar el resto de capítulos. Ver [docs/DEVELOPMENT_STATUS.md](docs/DEVELOPMENT_STATUS.md) y [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md).

## Qué hay aquí

- `scripts/audit_game.py`, `analysis/pe/strings_probe.py`: auditoría del ejecutable y de los datos ([docs/GAME_BINARY_AUDIT.md](docs/GAME_BINARY_AUDIT.md)).
- `scripts/find_seeds.py`, `scripts/generate_recomp.py`: catálogo de funciones y lift a C con PCRecomp.
- `scripts/build_desktop.ps1`, `native/desktop/host_native32.c`: build de referencia en Windows (MSVC x86) para comparar con el original.

## Qué no hay, ni habrá

Ningún archivo del juego ni el código C generado a partir de él: cada usuario los genera desde **su propia copia** (`hod3pc.exe` EU, SHA-256 `31d11e6e…314b869b`). `upstream/` y `recomp/generated/` están fuera de Git.

## Pasos (Windows)

```powershell
# 1. Referencias en upstream/ (PCRecomp y otras)
git clone https://github.com/sp00nznet/pcrecomp upstream/pcrecomp
# 2. Catálogo y lift desde tu copia
python upstream/pcrecomp/tools/disasm/disasm32.py <juego>/hod3pc.exe -o analysis/functions/catalog.json
python -I scripts/find_seeds.py <juego>/hod3pc.exe
python upstream/pcrecomp/tools/disasm/disasm32.py <juego>/hod3pc.exe --seed-functions analysis/functions/seeds.json -o analysis/functions/catalog.json
python scripts/generate_recomp.py <juego>/hod3pc.exe
# 3. Build de referencia (Visual Studio con C++ x86)
.\scripts\build_desktop.ps1
```

## APK para Android (ARM64, Android 10 o superior)

Las versiones publicadas no incluyen APK: la APK lleva dentro el código generado desde `hod3pc.exe`, así que cada usuario la compila desde su copia.

```powershell
# 1. PCRecomp en el commit c15bbe6 con el parche de este port
git -C upstream/pcrecomp checkout c15bbe6
git -C upstream/pcrecomp apply ../../patches/pcrecomp-hotd3.patch
# 2. Código generado (recomp/generated) desde tu hod3pc.exe EU
python -I scripts/generate_recomp.py <juego>/hod3pc.exe
# 3. Código fuente de SDL3 3.4.18 en .work/deps/SDL3-3.4.18; Android SDK 35 y NDK 28.2.13676358
cd android; .\gradlew.bat assembleDebug   # game/build/outputs/apk/debug/game-debug.apk
```

En la app, «Importar carpeta del juego» copia la carpeta elegida a la memoria privada y comprueba el SHA-256 de `hod3pc.exe`). Mantener pulsado II durante la partida pregunta si volver al lanzador.

Proyecto no oficial, sin relación con SEGA.
