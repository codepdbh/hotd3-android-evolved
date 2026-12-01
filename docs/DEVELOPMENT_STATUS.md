# Estado del desarrollo

## Nivel demostrado: 2 de 12 (3 en curso)

| Nivel | Estado | Evidencia |
|---|---|---|
| 1. Juego localizado y analizado | **hecho** | `GAME_BINARY_AUDIT.md` |
| 2. Código x86 recompilado | **hecho** | 11 989 entradas, 7 177 funciones con cuerpo, 0 errores; compila con MSVC (x86) y enlaza: `build/desktop/hotd3_ref.exe` |
| 3. Runtime funcional en escritorio | **en curso** | arranca el CRT, lee la configuración, crea la ventana y el dispositivo Direct3D 8 (referencia), busca las partidas y arranca hilos; termina con un fallo al acabar un hilo antes del primer frame |
| 4–12 | sin empezar | |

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

## Próximos pasos

1. Resolver el fallo al terminar el hilo (`KNOWN_ISSUES.md` 1) y llegar al primer frame en escritorio.
2. Averiguar por qué el dispositivo HAL devuelve `D3DERR_INVALIDCALL` en este PC (el de referencia sí se crea).
3. Implementar `pextrw` / `pavgb` / `pavgw` en el lifter (o usar `lift32_cpu`, que ya trae SSE empaquetado).
4. Direct3D 8 → Vulkan para Android, partiendo de `xbox-recomp-suite/sdk/runtime/gpu` (MIT) y de la lista de llamadas trazadas.
5. DirectInput 8 y DirectSound 8 sobre SDL3; memoria de invitado en un host de 64 bits (`RECOMP_MEM_BASE`).
