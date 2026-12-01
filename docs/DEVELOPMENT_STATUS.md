# Estado del desarrollo

## Niveles demostrados: 1, 2, 3 y 6 en el build de referencia de escritorio; en Android, ninguno todavía (4 y 5 sin empezar)

| Nivel | Estado | Evidencia |
|---|---|---|
| 1. Juego localizado y analizado | **hecho** | `GAME_BINARY_AUDIT.md` |
| 2. Código x86 recompilado | **hecho** | 11 989 entradas, 7 177 funciones con cuerpo, 0 errores; compila con MSVC (x86) y enlaza: `build/desktop/hotd3_ref.exe` |
| 3. Runtime funcional en escritorio | **hecho** (build de referencia, Windows) | dispositivo Direct3D 8 HAL, carga los 20 AFS, los 7 vídeos y los zip, bucle principal a ~30 fps, sus tareas con setjmp/longjmp |
| 6. Frames originales | **hecho en escritorio** | aviso de epilepsia, vídeo de introducción (con manchas verdes, KNOWN_ISSUES 4), attract con "NOW LOADING" / "PRESS START BUTTON", y la demo de instrucciones en 3D: escenario, zombis animados, escopeta y HUD (~33 fps, 180 s sin fallos) |
| 4, 5, 7–12 | sin empezar | |

## 2026-12-01

Hecho:

- Auditoría del ejecutable y de los datos.
- Repositorios clonados en `upstream/` (fuera de Git): PCRecomp `c15bbe6`, Hotd3pc_ArcadeMod `cbea03a` (sin licencia: solo referencia), xbox-recomp-suite `52d1584` (MIT; trae Direct3D 8 de Xbox sobre Vulkan), hotd-recomp `4094c36`.
- Catálogo de funciones (`disasm32` de PCRecomp): 11 945 funciones, 94,8 % del código; con 32 semillas de punteros (`scripts/find_seeds.py`): 11 989, 94,9 %.
- Lift (`scripts/generate_recomp.py`, `drive32` + `lift32`): 42 MB de C en 30 archivos, 20 s.
- Build de referencia (`scripts/build_desktop.ps1`, `native/desktop/host_native32.c`): MSVC x86, el C generado a `/Od`.
  - Registro servido desde un `.reg` propio (`build/desktop/profile/hotd3.reg`), nunca el real; sandbox para el resto.
  - `ChangeDisplaySettingsA` bloqueado; `CreateDevice` forzado a ventana: la pantalla del usuario no cambia.
  - `MessageBoxA` registrado y respondido sin mostrarse.
  - Traza de las 16 llamadas de `IDirect3D8` (lo que el Direct3D 8 de Android tendrá que responder).
  - Ejecución en un escritorio oculto (`native32_headless`); para Direct3D con GPU hace falta el escritorio real: se usó una ventana de 656×539, sin pantalla completa.

## 2026-12-01 (2)

- setjmp/longjmp del CRT enlazado en el exe: el lifter da punto de reanudación a sus llamadas directas (`patches/pcrecomp-hotd3.patch`) y el host responde `sub_00535018` / `sub_00534F9C` (los cuerpos levantados se renombran: las llamadas directas no pasan por la tabla de despacho).
- HAL: el host convertía la pantalla completa en ventana con back buffer `UNKNOWN`, que HAL rechaza; con X8R8G8B8 se crea. El dispositivo de referencia de Windows actual es NULLREF (no dibuja): por eso los frames salían negros.
- Diagnóstico: traza de IDirect3D8, contadores de dibujo, captura del back buffer cada 150 frames (`HOTD3_SHOTS`), excepciones nativas (`HOTD3_TRACE_EXC`).

- MMX del SSE en `lift32`: `pavgb`, `pavgw` (comprobadas contra la definición en 400 010 casos, 0 diferencias) y `pextrw r32, mm, imm`. El vídeo de introducción se decodifica.

- 1 225 métodos de 207 tablas virtuales (`vtable_scan.py` de PCRecomp) añadidos como semillas: la demo 3D llamaba a dos métodos que el catálogo no tenía (`0x45D280`, `0x45FEB0`). 11 905 entradas, 7 221 funciones con cuerpo.

## Próximos pasos

1. Manchas verdes del vídeo: otra instrucción MMX mal levantada en la compensación de movimiento (`KNOWN_ISSUES.md` 4); probar las funciones de Sofdec con `difftest` de PCRecomp.
2. Entrada: pulsar Start y jugar la primera escena en escritorio (DirectInput 8 sintético).
3. Direct3D 8 → Vulkan para Android, partiendo de `xbox-recomp-suite/sdk/runtime/gpu` (MIT) y de la lista de llamadas trazadas.
5. DirectInput 8 y DirectSound 8 sobre SDL3; memoria de invitado en un host de 64 bits (`RECOMP_MEM_BASE`).
