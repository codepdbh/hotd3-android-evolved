# Estado del desarrollo

## Niveles demostrados: 1, 2, 3 y 6 en escritorio; **4 y 6 en Android**: la APK corre el juego recompilado en un Samsung Galaxy S25 Ultra con imagen, y se juega con el táctil (capítulo 0, disparos y aciertos)

| Nivel | Estado | Evidencia |
|---|---|---|
| 1. Juego localizado y analizado | **hecho** | `GAME_BINARY_AUDIT.md` |
| 2. Código x86 recompilado | **hecho** | 11 989 entradas, 7 177 funciones con cuerpo, 0 errores; compila con MSVC (x86) y enlaza: `build/desktop/hotd3_ref.exe` |
| 3. Runtime funcional en escritorio | **hecho** (build de referencia, Windows) | dispositivo Direct3D 8 HAL, carga los 20 AFS, los 7 vídeos y los zip, bucle principal a ~30 fps, sus tareas con setjmp/longjmp |
| 6. Frames originales | **hecho en escritorio** | aviso de epilepsia, vídeo de introducción (con manchas verdes, KNOWN_ISSUES 4), attract con "NOW LOADING" / "PRESS START BUTTON", y la demo de instrucciones en 3D: escenario, zombis animados, escopeta y HUD (~33 fps, 180 s sin fallos) |
| 4. Compilación nativa ARM64 | **hecho** | el C generado, el núcleo win32hle de PCRecomp y el runtime del port compilan con el NDK 28.2 (clang, aarch64) y enlazan en un ejecutable de 14,9 MB; en el S25 Ultra (adb, sin ventana) corre 7 050 frames en 150 s pasando por la intro, el attract y la demo 3D, con los mismos contadores de dibujo que el build de Windows (DIP 11 850 y DIPUP 88 050 cada 150 frames) |
| 6 en Android | **hecho** | APK con SDL3 y Direct3D 8 sobre OpenGL ES 3 (Adreno 830): aviso, vídeo de introducción, título y menú en 3D, carga del capítulo 0, su escena y el juego: zombis, disparo con el táctil, impactos, HUD (2026-12-03) |
| 5, 7–12 | sin empezar o sin comprobar | el sonido se mezcla y se envía a AAudio pero no se ha comprobado de oído (el teléfono estaba en silencio) |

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

## 2026-12-02: Android ARM64

- `runtime/graphics/d3d8_hle.c`: Direct3D 8 completo de interfaz (IDirect3D8, IDirect3DDevice8 con sus 97 métodos, texturas, superficies, vertex e index buffers) sobre win32hle, con los recursos en memoria del invitado; backend de conteo (`d3d8_backend_null.c`).
- `runtime/input/dinput8_hle.c`, `runtime/audio/dsound8_hle.c`: DirectInput 8 (teclado y ratón) y DirectSound 8 (buffers con cursor en tiempo real, 3D listener / buffer / notify).
- `runtime/core`: host (`host_android.c`: unidades D: juego y C: escritura, registro en memoria), marcos de excepción y setjmp / longjmp (`eh_hle.c`), diagnóstico.
- Arreglos en win32hle (`patches/pcrecomp-hotd3.patch`): `PulseEvent` despierta a quien espera (antes solo reseteaba: el bucle principal del juego se quedaba esperando su temporizador de frame), `SuspendThread` real cuando un hilo se suspende a sí mismo (los hilos de CRI), pila del invitado devuelta al acabar cada hilo (cada evento de `timeSetEvent` es un hilo: ~900 en un minuto agotaban 3,5 GB), y el motivo de una reserva fallida en el log.
- Selección de dispositivo del juego (`sub 0x4B3430`): en ventana exige `D3DCAPS2_CANRENDERWINDOWED`.

## 2026-12-03: jugable en Android

- Lanzador Android Evolved (`LauncherActivity`): importa la carpeta del juego del jugador por SAF (copia a la memoria privada, comprueba el SHA-256 de `hod3pc.exe`), idioma del lanzador y del juego, imagen estirada o 4:3, botones táctiles (tamaño, opacidad), diagnóstico para copiar o guardar. El juego va en su propio proceso (`:game`).
- Mando (SDL3): stick izquierdo apunta, A / gatillo derecho dispara, B / X / gatillo izquierdo recarga, START, Select pausa. Sin probar con un mando real.
- **Huecos en las imágenes 2D** (logo, fondo y textos del menú en negro): `TextureCaps` anunciaba `D3DPTEXTURECAPS_SQUAREONLY`; con texturas solo cuadradas el juego trocea sus imágenes de 640 de ancho en 512 + 128 y crea texturas de 256 para el trozo de 512, dejando el resto sin dibujar. Caps realistas (sin SQUAREONLY, sin NULLREFERENCE ni Z-bufferless HSR).
- `Clear` respeta el viewport y sus rectángulos (antes borraba siempre toda la pantalla).
- Volcado de un frame bajo demanda: `adb shell touch /sdcard/Android/data/com.codepdbh.hotd3evolved/files/dump` escribe en `hotd3.log` cada dibujo del frame siguiente (estado, textura, primeros vértices).

## 2026-12-03 (2): rendimiento y calidad, en la GPU

Medido en un Redmi Note 8 (Adreno 610) en partida; todo el dibujo va por OpenGL ES 3 en la GPU, la CPU solo ejecuta el juego.

- **De 7 a 25–33 fps en partida** (55 fps en menús):
  - Vértices e índices por un anillo de 3 buffers con mapeo persistente (`GL_EXT_buffer_storage`) y fences: el `glBufferSubData` sobre un buffer en uso hacía que el driver de Adreno reservara memoria nueva en cada dibujo (mmap/munmap).
  - El código levantado compila con `-O2`.
  - `recomp_lookup` (los saltos indirectos) tiene una caché de 16 K entradas delante de la búsqueda binaria.
  - Los temporizadores de `timeSetEvent` van en un grupo de hilos en vez de un hilo por evento.
  - Lo que queda es CPU: ~15 % en los traspasos del cerrojo de la máquina (un hilo del invitado a la vez), ~3 % en x87, y el resto repartido en el código del juego.
- **Calidad**:
  - Se dibuja a la resolución de pantalla (múltiplos de 640×480: ×2 en 1080p) con MSAA 4× y filtrado anisótropo 16×, y se escala a la ventana en la GPU.
  - **Calidad automática adaptativa**: empieza en la máxima; si durante la partida la espera de la GPU es una parte real del frame (>18 %, dos ventanas de 3 s seguidas), baja un nivel: ×N + MSAA → ×N → ×1 + MSAA → ×1. No vuelve a subir.
  - En el Redmi Note 8 se queda en ×2 sin MSAA (1280×960), que va igual de rápido que ×1 porque ahí ya manda la CPU.
  - Selector en el lanzador: Automática / Máxima / Equilibrada (640×480 + MSAA) / Rendimiento (640×480).
- Adreno 610 sin S3TC: las texturas DXT se descomprimen en la CPU, solo al cargarlas.
- Perfilador por muestreo dentro de la app (`--profile 1` en `extra_args`, sin root): `[prof]` en `hotd3.log`.

## 2026-12-03 (3): resoluciones HD / Full HD y otras GPU (MediaTek: Mali, PowerVR)

- **Resolución interna por altura**: 480p, HD 720p, Full HD 1080p o la nativa de la pantalla; el ancho sigue la forma de la imagen en pantalla (estirada: 1560×720 / 2340×1080 en un móvil 19,5:9; 4:3: 960×720 / 1440×1080), así que se dibuja ya al tamaño final. El lanzador tiene **Resolución** (Automática / Nativa / Full HD / HD / 480p) y **Antialiasing** (MSAA 4× / 2× / desactivado).
- **Automática**: empieza en 720p con el antialiasing elegido; baja un nivel si la GPU frena los frames y sube si le sobra (hasta 1080p); un nivel del que bajó no se vuelve a probar.
- **Precisión del shader**: colores en `mediump` (16 bits en Adreno, Mali y PowerVR: el doble de rápido; con `highp` en todo, 720p bajaba de ~30 a ~20 fps en el Adreno 610), coordenadas de textura y niebla en `highp` (en 16 bits temblarían en Mali / PowerVR).
- **GPU por teselas** (Adreno, Mali, PowerVR): al presentar, profundidad / stencil (y el color MSAA ya resuelto) se descartan con `glInvalidateFramebuffer` si el juego los borró enteros, para no escribirlos a memoria.
- MSAA limitado a lo que la GPU admite por formato (`glGetInternalformativ`); si el back buffer no queda completo, se repite sin MSAA. Sin `GL_EXT_buffer_storage` los vértices van como arrays del cliente (el driver los copia al dibujar): en el Adreno 610, 24–32 fps, igual que el anillo persistente (mapear un rango por dibujo daba 8 fps). `--persistent 0` fuerza ese camino para probarlo.
- Medido en el Redmi Note 8 (Adreno 610) en partida: HD 720p sin MSAA 25–43 fps; Full HD 2340×1080 14–18 fps (sin MSAA) y ~10 (MSAA 4×); la automática se queda en 720p sin MSAA.
- Medido en un Galaxy S25 Ultra (Snapdragon 8 Elite, SM8750) en partida: la automática sube sola de 720p a **Full HD 2340×1080 con MSAA 4×** y se mantiene a **60 fps** (la GPU, ~0,5 ms por frame).
- **Sin probar todavía en MediaTek** (Dimensity / Helio con Mali o PowerVR): el código evita lo propio de Adreno, pero no hay resultados de esos teléfonos.
- Requisitos: Android 10+, ARM64 y OpenGL ES 3.0. Los teléfonos con Android de 32 bits (algunos Helio A / P con Android Go) no pueden instalarla: la memoria del juego (4 GB de direcciones) necesita un proceso de 64 bits.

## 2026-12-03 (4): fin de partida, tirones y velocidad

- **El mapa del recorrido tras GAME OVER se quedaba para siempre**: su final es una función (`0x46A380`) que el juego solo carga como constante (`mov eax, 0x46A380`) y llama luego por puntero; el lifter no la encontraba y la llamada fallaba 60 veces por segundo (`ICALL: unresolved VA 0x0046A380`). Un barrido de constantes `imm32` que apuntan a inicios de función tras relleno encontró 7 así; las 7 van en `REQUIRED_ENTRIES` (`scripts/generate_recomp.py`). Ahora: mapa → ranking → título → demo, como en la recreativa.
- **Cómo mide el juego el tiempo** (0x4B30E0–0x4B3427): un paso de mundo por frame, objetivo fijo de 1/60 s (`0x5E2FB8`), `Sleep` con lo que sobra; si un frame se pasa, salta dibujos y acumula una deuda (`0x9D4A50`) que paga sin dormir. Por eso cada tirón se veía como una caída **y luego un acelerón**.
- **Tirones**: un registro `[hitch]` (frames de más de 50 ms: tiempo del juego, esperando a otros hilos del invitado, texturas, lecturas) mostró dos causas:
  - el hilo principal esperando 35–80 ms a otro hilo del invitado (con un hilo a la vez, el decodificador de sonido o el cargador): ahora **el hilo que dibuja tiene prioridad mientras dibuja** (`host_lite.c`): solo cede la máquina si otro lleva más de 8 ms esperando, y los demás se la devuelven en cuanto la pide (los bucles miran cada 8192 vueltas). Si lleva más de 50 ms sin presentar un frame (una carga, en la que espera al cargador), vuelven los turnos normales: con la prioridad siempre activa, las cargas de 0,2 s tardaban 1–4 s;
  - `ReadFile` leía del disco con la máquina tomada: ahora la suelta mientras lee.
  - En el Redmi Note 8, la partida pasa de 25–35 a **28–51 fps**, con las cargas como antes (0,15–0,5 s).
- **Sin acelerones**: la deuda de tiempo del juego (`0x9D4A50`) se limita a tres frames en cada Present: tras un tirón el juego sigue en vez de correr para alcanzarlo; los frames solo lentos conservan su compensación. (Restar los tirones de `QueryPerformanceCounter` también lo evitaba, pero alargaba los fundidos y esperas del juego: descartado.)
- **Pistas de rendimiento de Android** (API 33+): el hilo que dibuja informa cada frame contra 1/60 s (activas en el S25).
- Opciones de diagnóstico en `extra_args`: `--hints 0`, `--priority 0`, `--read-unlocked 0`, `--yield-mult N`, `--catchup-cap 0`.
- Botones: en los menús se puede tocar la opción; **mantener pulsado II** pregunta si salir al lanzador (probado en el Redmi: vuelve al lanzador y termina el proceso del juego).

## 2026-12-03 (5): drivers de GPU personalizados e informes de fallos

- **Driver OpenGL ES personalizado** (lanzador, «Driver de GPU»): se instala un .zip con `libEGL*.so` y `libGLESv2*.so` ARM64 (y las bibliotecas que necesiten), por ejemplo una compilación de Mesa para Android; va a `files/drivers/<nombre>/` y el juego lo recibe con `--gl-driver <carpeta>`.
  - El lado nativo carga cada `.so` de la carpeta (`RTLD_GLOBAL`, en el orden que permitan sus dependencias) y pasa el EGL y el GLES a SDL (`SDL_HINT_EGL_LIBRARY`, `SDL_HINT_OPENGL_LIBRARY`). Si no carga o no crea el contexto ES 3.0, vuelve al driver del sistema y lo anota en `hotd3.log`.
  - El renderizador ya no enlaza `libGLESv3` / `libEGL`: sus 82 funciones GL se piden al contexto actual con `SDL_GL_GetProcAddress` (`runtime/graphics/gl_dyn.h`). Sin eso, las llamadas irían siempre al driver del sistema.
  - Los drivers Turnip / adrenotools de los emuladores son de **Vulkan** y se rechazan con ese motivo: este renderizador es OpenGL ES.
  - **Sin probar con un driver real**: no hay resultados con Mesa ni otro driver en un teléfono.
- **Informes de fallos a GitHub**: un fallo del proceso del juego (crash Java o nativo, ANR, fallo al iniciar) o una línea de error en `hotd3.log` hace que el lanzador, al volver, ofrezca el informe. «Enviar a GitHub» abre en el navegador un issue nuevo ya escrito (teléfono, GPU, driver, ajustes, últimas líneas del registro sin rutas) que el jugador revisa y publica con su cuenta. La app no tiene ningún token y no envía nada por su cuenta; el informe completo queda en el portapapeles por si el enlace lo recorta. También desde «Diagnóstico».
  - El juego anota sus crashes nativos en `hotd3.log` (`[hotd3] crash: signal 11 (SIGSEGV), address …, pc libmain.so+0x…`) y deja seguir al manejador de Android (tombstone y motivo de salida).
  - `hotd3.log` se abre antes de crear la ventana: los fallos de SDL o del contexto GL quedan registrados.
- Probado en el S25: con el driver del sistema a través del nuevo cargador, 60 fps en Full HD con MSAA 4× e imagen correcta (`GL driver: system, Adreno (TM) 830 | OpenGL ES 3.2`). Un `SIGSEGV` enviado al proceso del juego queda en `hotd3.log` y el lanzador muestra el aviso con «Enviar a GitHub». Sin probar: un driver personalizado real, la vuelta al del sistema cuando falla, la instalación desde el selector de archivos y el enlace abierto en el navegador.

## 2026-12-07: voces en bucle en las escenas durante la partida

- Síntoma (informado por el jugador): en las escenas con diálogo dentro de la partida, la voz suena los primeros segundos y luego repite ese trozo en bucle.
- Causa probable: CRI ADX lee las voces en streaming con `ReadFile` y una estructura `OVERLAPPED`, y comprueba cada lectura con `GetOverlappedResult`. win32hle ignoraba la `OVERLAPPED` (leía donde estuviera el puntero del archivo, no en su `Offset`, y no la marcaba como terminada ni señalaba su evento) y `GetOverlappedResult` fallaba siempre. Sin datos nuevos, el buffer de DirectSound (en bucle) repite lo primero que recibió.
- Arreglo (`kernel32_ext.c`, en `patches/pcrecomp-hotd3.patch`): con `OVERLAPPED`, `ReadFile` lee con `pread` en su `Offset`/`OffsetHigh`, deja `Internal` = 0 e `InternalHigh` = bytes leídos y señala `hEvent`; `GetOverlappedResult` devuelve ese resultado. El juego no usa `IDirectSoundNotify` (su GUID no está en el ejecutable).
- **Causa descartada (2026-12-15, S25)**: en la escena con diálogo del comienzo de la partida el registro no tiene ni una línea `[kernel32] ReadFile with OVERLAPPED` ni `GetOverlappedResult`: ahí el juego no usa ese camino, así que no está demostrado que este arreglo sea lo que las corrigió. **El jugador confirma que las voces ya suenan bien en el S25 (2026-12-15)**; la causa exacta queda sin identificar. Si vuelve a pasar: registrar por cada buffer en bucle lo reproducido y lo escrito con `Lock`, para ver cuándo deja de rellenarse.

## 2026-12-15: los archivos del juego, desde la memoria interna

- El juego lee sus archivos directamente de `hotd3androidevolved/` en la memoria interna (`/storage/emulated/0`), sin copiarlos (`SharedGameFolder.java`): las carpetas `exe`, `fs`, `fs2`, `language`, `media` y `mvi`, ahí mismo o dentro de una carpeta. El lanzador comprueba que estén los archivos necesarios y el SHA-256 de `hod3pc.exe` (otra vez solo si el archivo cambia) y pasa la carpeta con `--game`.
- Necesita «Acceso a todos los archivos» en Android 11 o posterior (permiso de almacenamiento en Android 10); el botón «Permitir acceso a la carpeta» abre esa pantalla. Con el permiso, la app crea la carpeta si no existe.
- Si la carpeta no está completa o no hay permiso, se usa la copia privada de «Importar». Las partidas guardadas siguen en la memoria privada.
- Probado en el S25: aviso y botón sin permiso; con permiso, los `.AFS` abiertos por el juego son los de la carpeta, y la partida va a unos 60 fps. La carga más larga tardó 969 ms (595 ms con la copia privada el 2026-12-03; una medida de cada una). Sin probar: Android 10, carpeta vacía o incompleta y ejecutable equivocado.

## Próximos pasos

1. Manchas verdes del vídeo: otra instrucción MMX mal levantada en la compensación de movimiento (`KNOWN_ISSUES.md` 4); probar las funciones de Sofdec con `difftest` de PCRecomp.
2. Rendimiento en teléfonos modestos: menos traspasos del cerrojo de la máquina entre hilos del invitado.
3. Descompresión DXT en la GPU donde no hay S3TC.
5. DirectInput 8 y DirectSound 8 sobre SDL3; memoria de invitado en un host de 64 bits (`RECOMP_MEM_BASE`).
