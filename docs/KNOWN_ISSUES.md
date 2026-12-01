# Problemas conocidos

1. **El build de referencia termina antes del primer frame.** Tras crear el dispositivo Direct3D 8 (referencia) y buscar las partidas, un hilo del juego (arranca en `0x46C750`, espera un estado en un bucle) termina y su retorno cae en la dirección centinela de native32 (`AV at DEAD0000 in 00534F9C`, el CRT). El proceso acaba sin mensaje. Pendiente: cómo native32 cierra los hilos del invitado y si `0x534F9C` (`_threadstartex` del CRT) debería llamar a `ExitThread`. Traza: `PCRECOMP_FAULTTRACE=1`.
2. **HAL rechazado en este PC.** `CreateDevice` HAL (vertex processing por hardware, D24S8, 640×480) devuelve `D3DERR_INVALIDCALL` incluso sin multisample ni back buffer bloqueable; el juego cae al rasterizador de referencia (lento). Sin investigar todavía.
3. **En el escritorio oculto no hay Direct3D con GPU** (`GetDeviceCaps` → `D3DERR_NOTAVAILABLE`): el juego sale con código 1. Las pruebas con gráficos necesitan una ventana pequeña en el escritorio real.
4. **Instrucciones sin implementar** en el lift: `pextrw` (192), `pavgb` (20), `pavgw` (4), `fnstenv` / `fldenv` (2). Quedan como `RECOMP_TODO` en el C; probablemente en el decodificador de vídeo de Sofdec.
5. **Partidas en una ruta fija de Windows XP** (`C:\Documents and Settings\User\Application Data\SEGA\THE HOUSE OF THE DEAD3\`): en este PC no existe; habrá que redirigirla.
