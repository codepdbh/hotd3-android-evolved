# The House of the Dead III — Android Evolved

Port en desarrollo de **The House of the Dead III (PC, 2005)** a Android ARM64 por **recompilación estática** del ejecutable original con [PCRecomp](https://github.com/sp00nznet/pcrecomp): sin Wine, sin Box64, sin emulación de Windows.

**Estado:** la APK (ARM64) corre el juego recompilado en un Galaxy S25 Ultra y se juega con el táctil: vídeos, menús en 3D, el capítulo 0 con zombis, disparos y HUD. Falta comprobar el sonido de oído, las manchas verdes de los vídeos y probar el resto de capítulos. Ver [docs/DEVELOPMENT_STATUS.md](docs/DEVELOPMENT_STATUS.md) y [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md).

## Qué hay aquí

- `scripts/audit_game.py`, `analysis/pe/strings_probe.py`: auditoría del ejecutable y de los datos ([docs/GAME_BINARY_AUDIT.md](docs/GAME_BINARY_AUDIT.md)).
- `scripts/find_seeds.py`, `scripts/generate_recomp.py`: catálogo de funciones y lift a C con PCRecomp.
- `scripts/build_desktop.ps1`, `native/desktop/host_native32.c`: build de referencia en Windows (MSVC x86) para comparar con el original.

## Archivos excluidos de Git

Los archivos originales del juego y el código C generado a partir de ellos quedan fuera de Git. Para compilar el port se usa **tu propia copia** (`hod3pc.exe` EU, SHA-256 `31d11e6e…314b869b`).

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

1. Descarga e instala la APK ARM64 de [GitHub Releases](https://github.com/codepdbh/hotd3-android-evolved/releases). El teléfono necesita OpenGL ES 3.0.
2. Crea la carpeta `hotd3androidevolved` en la memoria interna del teléfono y copia en ella las carpetas de tu juego de PC: `exe` (con el ejecutable europeo `hod3pc.exe`), `fs`, `fs2`, `language`, `media` y `mvi`.
3. Abre el lanzador, pulsa **Permitir acceso a la carpeta** y concede el permiso: el juego se lee de ahí, sin copiarlo (el lanzador verifica el SHA-256 del ejecutable). Sin ese permiso, **Importar carpeta del juego** copia los datos a la memoria privada de la app.

La APK incluye el port recompilado. Los datos del juego salen de tu copia. Si tenías instalada una APK de depuración con otra firma, Android requiere desinstalarla antes de instalar la APK release. Al desinstalar se borran los archivos importados, las partidas y los ajustes de esa instalación; la carpeta `hotd3androidevolved` se queda.

## Compilar la APK en Windows

```powershell
# 1. PCRecomp en el commit c15bbe6 con el parche de este port
git -C upstream/pcrecomp checkout c15bbe6
git -C upstream/pcrecomp apply ../../patches/pcrecomp-hotd3.patch
# 2. Código generado (recomp/generated) desde tu hod3pc.exe EU
python -I scripts/generate_recomp.py <juego>/hod3pc.exe
# 3. Código fuente de SDL3 3.4.18 en .work/deps/SDL3-3.4.18; Android SDK 35 y NDK 28.2.13676358
cd android; .\gradlew.bat assembleDebug   # game/build/outputs/apk/debug/game-debug.apk
```

Mantener pulsado II durante la partida pregunta si volver al lanzador.

Proyecto no oficial, sin relación con SEGA.
