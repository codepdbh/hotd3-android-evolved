# Auditoría del juego (hotd3)

Todo se obtuvo leyendo los archivos (solo lectura). Herramientas: `scripts/audit_game.py` (pefile), Capstone, PCRecomp (`analyze_sections.py`, `disasm32.py`), `analysis/pe/strings_probe.py`.

## Instalación

- Carpeta: `hotd3/THE HOUSE OF THE DEAD3_EU/` (958 archivos, 447,5 MB). Edición europea.
- `hod3pc.exe` está dos veces (raíz y `exe/`), idénticos.

| Archivo | Tamaño | SHA-256 | Papel |
|---|---|---|---|
| `hod3pc.exe` | 2 228 224 | `31d11e6e…314b869b` | **el juego** |
| `hod3launch.exe` | 98 304 | `de8c8392…d4e87104` | configurador (DirectDraw, DirectInput 3): escribe el registro y lanza el juego |
| `exe/KeyMask.dll` | 229 444 | `d1094981…afb4b03` | bloqueo de teclas de Windows (`StartKeyMask` / `StopKeyMask`) |
| `exe/drvmgt.dll`, `exe/secdrv.sys` | | | SafeDisc (Macrovision `secdrv.sys` 4.00.060); el ejecutable no los usa |

Revisión: MD5 `b8af47f16d5e43cddad8df0a6fdb46f5` = «REVELATION No-CD» en la tabla de Hotd3pc ArcadeMod. **Sin el envoltorio SafeDisc**: el código no está cifrado (entropía de `.text` 6,2–6,8 en todas las ventanas de 64 KB; el punto de entrada es el arranque normal del CRT de MSVC). `analyze_sections.py` de PCRecomp: «No known protection/packer indicators found»; la firma `BoG_` es una coincidencia de 4 bytes. Ruta del PDB en el binario: `e:\hod3pc_cvs\hod3pc\build\hod3xb\hod3pc_src\Release\hod3pc.pdb` (la versión de PC se compiló del código de Xbox).

## hod3pc.exe

- PE32, i386 (`0x14C`), base `0x400000`, **sin relocations**, MSVC 7.0 (enlazador 7.0), subsistema GUI.
- Punto de entrada RVA `0x13471E` (CRT `WinMainCRTStartup`).

| Sección | VA | Tamaño virtual | Entropía | |
|---|---|---|---|---|
| `.text` | 0x401000 | 0x1424B8 | 6,49 | código |
| `PSFD00`, `PSFD_I`, `PSFD_P`, `PSFD_B` | 0x544000–0x548910 | ~12 KB | 2,4–5,8 | código ejecutable adicional |
| `.rdata` | 0x549000 | 0x7B138 | 4,74 | |
| `.data` | 0x5C5000 | 0x533BB4 (0x57000 en disco) | 3,61 | 5,2 MB de BSS |
| `.rsrc` | 0x6F9000 | 0x33B6 | | icono, menús, aceleradores |

### Importaciones (confirmadas en la tabla del PE)

| DLL | Funciones |
|---|---|
| `d3d8.dll` | `Direct3DCreate8` (SDK 120) → **Direct3D 8** |
| `DINPUT8.dll` | `DirectInput8Create` → **DirectInput 8** |
| `DSOUND.dll` | ordinal 11 (`DirectSoundCreate8`) → **DirectSound 8** |
| `WINMM.dll` | `timeSetEvent`, `timeKillEvent`, `timeBeginPeriod`/`EndPeriod`, `mmio*` (lectura de WAV) |
| `KERNEL32.dll` | 108 (archivos, hilos, heap, sincronización) |
| `USER32.dll` | 33 (ventana, mensajes, `MessageBoxA`, `ChangeDisplaySettingsA`) |
| `GDI32.dll` | `GetStockObject`, `GetDeviceCaps` |
| `ADVAPI32.dll` | `RegOpenKeyExA`, `RegQueryValueExA`, `RegSetValueExA`, `GetUserNameA` |

Sin Winsock (no hay juego en red en el PC). `d3dxof.dll` aparece como texto pero no se importa.

## Lo que usa el juego, observado al ejecutarlo (build de referencia)

- Direct3D 8: `GetAdapterCount`, `GetAdapterIdentifier`, `GetAdapterDisplayMode`, `GetAdapterModeCount`, `EnumAdapterModes`, `GetDeviceCaps` (HAL y REF), `CheckDeviceType`, `CheckDeviceFormat` (texturas, render targets, profundidad D24S8 = 75 / D24X8 = 77 / D16 = 80), `CheckDepthStencilMatch`, `CheckDeviceMultiSampleType` (2×), `CreateDevice` con vertex processing por hardware (flags `0x44`), back buffer 640×480 X8R8G8B8 (22), bloqueable, intervalo inmediato.
- Pide pantalla completa primero; si HAL falla, ventana 640×500 con el rasterizador de referencia.

## Configuración (registro)

`HKLM\Software\SEGA\hod3\Settings` (única clave que abre el juego; función `0x4B1CC0`):

- `Played` debe existir; si no: «You can only start this game from the launcher.»
- `Path` (texto): carpeta del juego; el juego hace `SetCurrentDirectory(Path + "\exe\")` y lee `..\media`, `..\fs2`.
- DWORD: `CtrlType1p/2p`, `MouseShoot`, `MouseReload`, `Keyboard{1p,2p}{Shoot,Reload,Up,Down,Left,Right,Start,Center}` (códigos DirectInput), `GamePad{1p,2p}{1..4,Vb}`, `GraphicResolution` (0 = 640×480), `ScreenMode`, `FrameRate`, `Anti`, `Texture`, `ColorMode`, `Model`, `Language`.
- El lanzador además escribe `Settings2` (`SavePath`, `WindowedMode`).
- Partidas: `C:\Documents and Settings\<usuario>\Application Data\SEGA\THE HOUSE OF THE DEAD3\HOD3.DAT` y `save.DAT` (ruta fija de Windows XP).

## Datos

| Carpeta | Contenido | Formato |
|---|---|---|
| `fs/` | 20 `.AFS` (BGM, MDL, MOT, SPR, X3D, VOICE_US, SE_US…) 229,6 MB + `EVTBL.BIN` | contenedores AFS de CRI (`AFS\0` + tabla) |
| `fs2/` | 324 `.zip` (sprites, texturas `xtx_*`, extras por idioma) 61,1 MB | ZIP |
| `media/` | 576 `.aif` 37,4 MB | **RIFF/WAVE** PCM 16 bits mono 22 050 Hz pese a la extensión |
| `mvi/` | 7 `.SFD` 111,7 MB (`CHAPTER0..5_US`, `TITLE_US_CS`) | Sofdec de CRI: MPEG-1 sistema (`00 00 01 BA`) con audio ADX |
| raíz | `*.BMP` | imágenes del lanzador |

**CRI Middleware enlazado estáticamente**: ADX (ADXT 9.19, ADXF 7.14, ADXPC Pro 1.12) y Sofdec (`mwPlyCreateSofdec`). El juego decodifica sus vídeos y su audio ADX él mismo: al recompilar el ejecutable se recompilan con él; no hace falta un códec externo. Las instrucciones MMX/SSE enteras (`pextrw`, `pavgb`, `pavgw`) están casi con seguridad en su decodificador MPEG.

## Riesgos de recompilación

1. Direct3D 8, DirectInput 8 y DirectSound 8: el runtime portable de PCRecomp (`win32hle`) llega a DirectX 6, DirectInput 3/5 y DirectSound 1. Hay que escribirlos (en Android sobre Vulkan / SDL3).
2. Instrucciones sin implementar en el lifter de registros globales: `pextrw` 192, `pavgb` 20, `pavgw` 4, `fnstenv`/`fldenv` 2; `lcall`, `arpl`, `aas` 1 cada una (probablemente datos).
3. Hilos: el juego crea hilos (ADX, Sofdec, un bucle en `0x46C750`); el arranque actual falla al terminar uno (ver `KNOWN_ISSUES.md`).
4. Rutas de Windows XP fijas para las partidas.
5. El código generado deriva del juego: no se publica (`recomp/generated/` está fuera de Git).
