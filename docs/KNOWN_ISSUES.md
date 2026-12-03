# Problemas conocidos

1. ~~**El build de referencia termina antes del primer frame.**~~ Resuelto: era el longjmp del CRT enlazado (no un hilo). Texto original: Tras crear el dispositivo Direct3D 8 (referencia) y buscar las partidas, un hilo del juego (arranca en `0x46C750`, espera un estado en un bucle) termina y su retorno cae en la dirección centinela de native32 (`AV at DEAD0000 in 00534F9C`, el CRT). El proceso acaba sin mensaje. Pendiente: cómo native32 cierra los hilos del invitado y si `0x534F9C` (`_threadstartex` del CRT) debería llamar a `ExitThread`. Traza: `PCRECOMP_FAULTTRACE=1`.
2. ~~**HAL rechazado en este PC.**~~ Resuelto: back buffer X8R8G8B8 en vez de UNKNOWN al forzar ventana. Texto original: `CreateDevice` HAL (vertex processing por hardware, D24S8, 640×480) devuelve `D3DERR_INVALIDCALL` incluso sin multisample ni back buffer bloqueable; el juego cae al rasterizador de referencia (lento). Sin investigar todavía.
3. **En el escritorio oculto no hay Direct3D con GPU** (`GetDeviceCaps` → `D3DERR_NOTAVAILABLE`): el juego sale con código 1. Las pruebas con gráficos necesitan una ventana pequeña en el escritorio real.
4. **Manchas verdes en el vídeo** donde hay movimiento: los macrobloques predichos salen sin croma. El verde total (Y=U=V=0) se resolvió con `pavgb` / `pavgw` / `pextrw`; queda otra instrucción MMX mal levantada. Sin implementar aún: `fnstenv` / `fldenv` (2), `lcall` / `arpl` / `aas` (1, probablemente datos).
5. **Partidas en una ruta fija de Windows XP** (`C:\Documents and Settings\User\Application Data\SEGA\THE HOUSE OF THE DEAD3\`): en este PC no existe; habrá que redirigirla.
6. **Prueba diferencial de las 18 funciones con MMX** (`scripts/test_desktop.ps1`, 40 casos cada una, contra Unicorn): 5 coinciden 40/40 (`4EB2BD`, `4EBDF1`, `545610`, `5457E0` y el resto de PSFD 39/40). `5259E0` y `525ED0` fallan 7/40 con el código levantado fallando donde la CPU termina: primeras sospechosas de las manchas verdes. El grupo `52D570`–`52F2B0` falla 0/40 por el arnés (la CPU se para en la llamada a `52D560`).
   Descartado con pruebas (2026-12-01):
   - Cobertura: todas las instrucciones MMX de las 18 funciones (32 mnemónicos, 3 880 usos) están en las tablas del lifter (`prefetcht0` es una pista sin efecto).
   - Ayudantes MMX del runtime: `mmx_selftest.c` de PCRecomp, 0 fallos.
   - `pavgb` / `pavgw`: 400 010 casos contra la definición, 0 diferencias.
   - Los 7/40 fallos de `5259E0` / `525ED0` (una IDCT MMX) son con un número de bloques negativo; el cálculo levantado (`cdq`, `and`, `add`, `sar`) y el bucle (`dec` + `jle`) son correctos: probablemente memoria que el arnés no mapea, no el fallo del vídeo.
   - Registros MMX entre hilos: native32 guarda y repone `g_mm` al cambiar de hilo.
   Siguiente: comparar con el ejecutable original (mismo vídeo, mismo frame) y medir si las manchas son de macrobloques predichos (P/B) o de la conversión YUV → RGB.
7. **SuspendThread sobre otro hilo en marcha** no lo detiene (win32hle ejecuta un hilo del invitado a la vez); solo el que se suspende a sí mismo espera de verdad.
8. **KeyMask.dll** se carga pero su código no se ejecuta (`StartKeyMask` / `StopKeyMask` sin respuesta): solo bloquea teclas de Windows, sin efecto en Android.
9. **En teléfonos modestos la partida va a 25–33 fps** (Redmi Note 8, Adreno 610, Snapdragon 665): el límite es la CPU (el código levantado y los traspasos entre hilos del invitado), no la GPU. Bajar la calidad gráfica no lo mejora; la calidad automática lo detecta y se queda en HD 720p sin MSAA. Full HD es demasiado para el Adreno 610 (14–18 fps).
10. **GPU de MediaTek (Mali en Dimensity / Helio G, PowerVR en Helio A / P) sin probar**: no hay resultados en esos teléfonos. Si algo falla, el diagnóstico del lanzador incluye la GPU y el registro.
