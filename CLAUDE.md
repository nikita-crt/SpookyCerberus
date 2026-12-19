# Cyborg Kitty — guía para Claude

Recompilación estática (AOT) de **Rengoku II: The Stairway to H.E.A.V.E.N.** (PSP, `ULUS10127`). Es un **fork de
Ocean Crab** (SpongeBob: Truth or Square, `/home/arce/projects/psp-recomp/PSPRecomp`): el traductor PSPRecomp, el
renderer Vulkan, la ventana SDL, el audio SAS y la tarjeta de memoria vienen de ahí.

## Reglas

- **Ocean Crab no se toca.** Nada de Rengoku va al repo de Ocean Crab ni a su carpeta. Los cambios al framework que
  Rengoku necesite (codegen, decoder, contexto) se hacen **aquí**, en el fork. El remoto `upstream` es Ocean Crab
  (solo para traer cambios suyos si el usuario lo pide).
- **Explicar antes de tocar el codegen** (`tools/codegen_main.cpp`, `src/program_analysis.cpp`, `src/decoder.cpp`,
  `include/psprecomp/allegrex_context.hpp`) y esperar visto bueno.
- Commits chicos, Conventional Commits, como en Ocean Crab.
- **No subir** `profiles/rengoku2/original/` (ISO extraída, EBOOT descifrado), `profiles/rengoku2/generated/`,
  `out/` ni dumps: son del juego (copyright). Ya están en `.gitignore`.
- Responder en español; el usuario no es programador: explicar sin jerga, código legible.
- Pruebas headless: `SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy PSPRECOMP_MEMORY_STICK=off PSPRECOMP_DISCORD=0`.
- PPSSPP es solo **referencia** de comportamiento (GPL): no copiar su código.

## Compilar y correr

```bash
cmake -S . -B out/kitty -G Ninja -DCMAKE_BUILD_TYPE=Release -DPSPRECOMP_PROFILE=rengoku2 -DPSPRECOMP_NATIVE_CPU=ON
cmake --build out/kitty -j$(nproc)
# corpus (5 s; tras cambiar el codegen o el EBOOT):
./out/kitty/psp_recomp profiles/rengoku2/original/ULUS10127_EBOOT.ELF --auto profiles/rengoku2/generated 0x08804000 0x4000
./out/kitty/profiles/rengoku2/Rengoku2Native --eboot profiles/rengoku2/original/ULUS10127_EBOOT.ELF \
    --game-dir profiles/rengoku2/original
```

### Launcher (CyborgKitty)

`profiles/rengoku2/launcher/` (`-DRENGOKU_LAUNCHER=ON`), adaptado del de Ocean Crab: elegir la ISO (copia el DLC
`ULUS10127_DATA0000` si está junto a ella), el EBOOT descifrado, compilar el juego como `.so` y Jugar; fondo PIC1,
ícono ICON0, **Movies** (los 21 PSMF del archivo; `launcher/catalog.cpp` les pone nombre, reproductor PSMF propio en `launcher/media.cpp`), videos de fondo, **música** (las 44 pistas, con aleatorio), **Museum** (salas History, Models, Sounds `launcher/sounds.cpp`, Text `launcher/texts.cpp`, Textures, Movies, Unused, Your collection `launcher/collection.cpp`), **Models** (pestañas Models y Levels: modelos GMO, `launcher/gmo.cpp`; biblioteca, dibujado y exportación .glb en `launcher/models.cpp`; la compresión del juego en `launcher/lz.cpp`), **Textures** (las 845 imágenes GIM/PNG, con las pieles de los robots, `launcher/textures.cpp`; `--extract <carpeta>` las saca en PNG con música, videos, efectos, textos y todos los modelos en .glb), History (`launcher/history.cpp`, del documento de investigación, en inglés) y actualizaciones (releases de
`santiagoarce-rgb/CyborgKitty`, versión `CYBORGKITTY_VERSION` en `launcher/CMakeLists.txt`). Sin los visores de
SpongeBob. Datos en `~/.local/share/cyborgkitty` (`game/`, `build/`, `memstick/`, que el launcher pasa como
`PSPRECOMP_MEMORY_STICK`). AppImage: `packaging/appimage/build.sh out/appimage`; Windows: `packaging/windows/build.sh out/windows` (con `makensis` en el PATH hace el `Setup.exe`; si no, sirve el NSIS de Windows con Wine). Probar sin tocar datos:
`CYBORGKITTY_DATA=<carpeta>`, `CyborgKitty --disc <iso> --eboot <elf> --build --play`, capturas con
`CYBORGKITTY_SHOT=<bmp>` (`CYBORGKITTY_SHOT_HISTORY=<capítulo>`, `CYBORGKITTY_SHOT_EBOOT_HELP=1`), con
`SDL_VIDEODRIVER=offscreen`; `CYBORGKITTY_MOVIE=<entrada>` reproduce un video, `CYBORGKITTY_SHOT_MOVIES=1` abre la lista, `CYBORGKITTY_SHOT_TEXTURES=gallery[:<búsqueda>]` o `=<nombre>` la galería, `CYBORGKITTY_SHOT_MUSEUM=1` el museo, `CYBORGKITTY_SHOT_SOUNDS=1` / `_UNUSED=1` / `_COLLECTION=1` esas salas, `CYBORGKITTY_SHOT_LEFTOVERS=<búsqueda o tipo 1-5>` la pestaña Program's text (`launcher/program_text.cpp`), `CYBORGKITTY_SHOT_TEXT=<búsqueda>` la sala Text, `CYBORGKITTY_SHOT_MODELS=<nombre del modelo>` el visor (`R2_F1_map01` abre ese nivel). Archivo DATA ("MCD3", `launcher/archive.cpp`), compresión, GMO, textos, sonidos y videos: `docs/formats/rengoku2.md`.

## Datos del juego

- ISO del usuario: `/mnt/BIG_GAMES/ROMS/PSP/rengoku 2 + dlcs/` (v1.02, SHA-1 `634131fc…`); DLC en `*_DATA0000`
  (copiado a `profiles/rengoku2/original/dlc/`). EBOOT descifrado con PPSSPP: SHA-1 `786a84a2…`.
- Módulo `Ren59`, entrada `0x08902F70`, `.text` `0x08804000–0x089181D4`, imagen hasta `0x08AB27A8` (la arena de
  memoria empieza en `0x08AB4000`).
- `USRDIR/DATA000.BIN` es el índice ("MCD3") de `DATA001–005.BIN`, donde van modelos, videos y música.
  `USRDIR/DLL/*.prx` son módulos de Sony (atrac3plus, mpeg, libfont, sascore…): `sceKernelLoadModule` solo devuelve
  un id, el HLE hace su trabajo.

## Dónde está cada cosa

| Ruta | Qué es |
|---|---|
| `profiles/rengoku2/host/spongebob_profile.cpp` | HLE heredado de Ocean Crab (hilos, IO, GE, audio, display), ajustado a Rengoku |
| `profiles/rengoku2/host/rengoku_kernel.inc` | Kernel que SpongeBob no usaba: semáforos, event flags, sleep/wakeup, lecturas asíncronas, módulos, energía, UMD |
| `profiles/rengoku2/host/rengoku_stubs.cpp` | Sustitutos vacíos de los módulos propios de SpongeBob (co-op, trucos, niveles…) |
| `profiles/rengoku2/host/` (resto) | Renderer, ventana, menú F1, audio, tarjeta de memoria: copias de Ocean Crab |
| `NOTES.md` | Bitácora (heredada de Ocean Crab; las sesiones de Rengoku van en una sección propia) |

Para todo lo demás del runtime (variables `PSPRECOMP_*`, menú F1, renderer) vale la guía de Ocean Crab:
`/home/arce/projects/psp-recomp/PSPRecomp/CLAUDE.md`.

## Estado (2026-12-18)

Llega al primer nivel: logos de Konami/Hudson, título (fondo en video), nombre (OSK), nivel 1 y menú de estado.
En el título **círculo** acepta (estilo japonés). La intro (película de ~2 870 cuadros) se salta con **START**. Guion
headless hasta el nivel: `PSPRECOMP_INPUT_SCRIPT=1000-1010=0x8,1300-1320=0x2000,1600-1615=0x2000,1900-1915=0x2000`
(la película de la historia y luego el nivel hacia el cuadro ~3000). Los guiones de antes de que las películas
funcionaran (nivel en ~2400) ya no sirven.

- Kernel propio en `host/rengoku_kernel.inc` (semáforos, event flags, sleep/wakeup, lecturas async, interrupción
  VBlank: el juego cuenta cuadros en su handler `0x088838F8`).
- `host/rengoku_atrac.cpp` (música), `host/rengoku_mpeg.cpp` (videos PSMF, FFmpeg), `host/rengoku_utility.cpp`
  (red/compartir se cierran como cancelados). **Teclado del nombre** (`host/rengoku_keyboard.*`, ImGui sobre el juego):
  teclado de la PC, control (cruz/cuadrado/triángulo/Select/Start/círculo) o clic; hasta 8 letras (outTextLimit = caracteres,
  búfer de 17). El diálogo sigue visible hasta que el jugador termina (`answer_keyboard` en `rengoku_utility.cpp`).
  `PSPRECOMP_PLAYER_NAME` o una corrida de prueba contestan al instante; `PSPRECOMP_KEYBOARD=1|0` lo fuerza;
  `PSPRECOMP_KEYBOARD_TYPE=<texto>` escribe solo (pruebas, con `PSPRECOMP_WINDOW_SHOT`). Una grabación guarda cada nombre en
  `<grabación>.keyboard` (`<updates><tab><nombre>`) y la reproducción espera los mismos updates: queda idéntica.
- Renderer: sprites girados (`accumulate_gpu_rectangle`) y texturas dentro de un target (`find_texture_target`:
  el brillo copia la pantalla en columnas de 32 px que **se repiten**: sin repetirlas salían robots fantasma).
  **Stencil del PSP** (vive en el alfa del framebuffer): el patrón de hexágonos (`0x040DBE00`) se pinta sobre toda la
  pantalla con prueba de stencil; en Vulkan hay stencil real (`stencil_key`/`stencil_state`), los dibujos sin stencil no
  escriben alfa y los targets empiezan con alfa 0.
- **Películas** (`rengoku_mpeg.cpp`): los timestamps de `SceMpegAu` van palabra alta y luego baja (al revés el reloj del
  audio quedaba en 0 y el video se detenía a los 50 cuadros). El juego copia cada imagen al framebuffer con
  `sceDmacMemcpy`, sin el GE: `note_vram_copy` lo anota y `present_display_frame` muestra la VRAM mientras haya copias
  recientes al framebuffer mostrado. `PSPRECOMP_MPEG_LOG` traza cada llamada.
- Audio: `sceAudioSetChannelDataLen` (el juego reserva canales de 256 muestras y manda 2048: la música iba 8× rápido).
- Depuración: `PSPRECOMP_THREAD_DUMP=<cuadro>`, `PSPRECOMP_MPEG_DUMP=<archivo>`, `PSPRECOMP_MPEG_ES_DUMP=<archivo>`,
  `PSPRECOMP_GE_LIST_DRAWS=<cuadro>` (cada dibujo de ese cuadro con su número) y `PSPRECOMP_GE_SKIP_DRAWS=<a>-<b>`
  (los omite: bisección por número de dibujo, la forma más rápida de saber quién pinta algo).
- Menú F1 adaptado: Cyborg Kitty (versión de `launcher/CMakeLists.txt`) | Settings | Game | Developer (texturas). Lo de
  SpongeBob (trucos, co-op, niveles, distancia de dibujo, 60 fps, cámara con stick...) se quitó: su código usaba
  direcciones de SpongeBob. Modo foto sí (cámara libre), sin congelar el mundo. Datos en `~/.local/share/cyborgkitty`.
- Guardar funciona (terminal → Load Data → Continue Game); `ms0:` de getstat/open va a la tarjeta, como el diálogo.
- **Grabaciones** (`PSPRECOMP_INPUT_RECORD/REPLAY`): el nombre del jugador cambia la partida; reproducir con el mismo
  `PSPRECOMP_PLAYER_NAME` (si no, se desincroniza tras la pantalla del nombre); las nuevas traen su `.keyboard`. `~/rengoku_run2.bin` (con
  `PSPRECOMP_PLAYER_NAME=TUNOMBR`, se grabó cuando el nombre se cortaba a 7 letras, y tarjeta vacía) llega al piso 2, el jefe, guarda 3 veces, Gallery y Official Site.
- Título (con partida): Continue Game / Purgatorium Mode / Gallery / Official Site (START en el título abre el menú).
  **Official Site** abre el sitio archivado (`web.archive.org/.../rengoku.jp/psp/top/`, el de `/en/top` nunca se
  archivó) con xdg-open (SDL_OpenURL decía que sí sin abrir nada); `PSPRECOMP_OFFICIAL_SITE=<url>|off`, apagado en
  corridas de prueba. Antes inicia la pila de internet (`sceNetInet`/Resolver/Apctl/Ssl/Http, stubs en `rengoku_utility.cpp`)
  y borra su heap principal (FPL de 20 MiB) para darle 12 al navegador: el arena de usuario ahora **devuelve memoria**
  (`allocate_user_range`/`free_user_range`, FPL y particiones; sin espacio = `NO_MEMORY`).
- **60 fps**: el juego termina cada cuadro en `0x08883F6C` esperando VBlanks hasta que `GetVcount` avanza el byte
  `0x08AB15E8` (2 en los niveles = 30 fps). Ponerlo en 1 da 60 fps, **pero la lógica avanza un paso fijo por cuadro**
  (verificado: el cuadro N es idéntico a 30 y a 60), así que va al doble de velocidad (igual que el parche de PPSSPP).
  Solo `PSPRECOMP_FRAME_RATE=60[@cuadro]` lo activa (experimentos); `[Timing] FrameRate` se ignora.
- **Movimiento suave / 60 fps reales** (`[Rendering] FrameInterpolation`, F1 › Graphics › Motion, `PSPRECOMP_INTERPOLATE=0|1`
  fuerza; `ge_gpu_backend_finish_color_frame` en `ge_gpu_backend_vulkan.cpp`): la lógica sigue a 30; al llegar el cuadro N se
  guarda y en ese VBlank se dibuja el de en medio entre N-1 y N (cada batch se empareja con el de N-1 de igual textura +
  destino + nº de vértices **más cercano en el mundo** (centro de sus vértices × `model_to_world`; el orden de dibujo cambia
  y emparejar gemelos por orden hacía objetos duplicados), salvo que el del mismo orden esté a ≤ 64 unidades (las ~300
  tiras del personaje conservan su orden y "la más cercana" podía ser la tira vecina); a más de 256 es otro objeto. Lo que no se empareja (un
  brillo cuyas UV cambian cada cuadro) se mueve solo con la cámara (`world_to_clip` a medias × su mundo). El destino
  "pantalla mostrada" cuenta igual en los dos búferes del doble búfer), promediando la
  matriz y los vértices (ya posados por el skinning: las animaciones también salen suaves); en el VBlank siguiente, N. 2D
  (through) y clears tal cual; si la matriz salta > 35 % (corte de cámara), N. Menús que ya van a 60 (1 VBlank) no se tocan.
  Solo ventana Vulkan directa, sin pantalla dividida. Costo: ~17 ms de retraso, el doble de GPU (GTX 1650 a 6x + MSAA 4x
  sigue en 60 con ~6 ms libres). `PSPRECOMP_INTERPOLATE_LOG` cuenta batches emparejados; `PSPRECOMP_WINDOW_SHOT_RANGE=a-b`
  captura **cada** imagen presentada en esos cuadros del juego (también las intermedias).
- **Memoria de GPU llena** (p. ej. 3 juegos a 6x + MSAA 4x en 4 GB): `create_image`/`ensure_target` limpian lo que dejaron a
  medias, liberan texturas viejas y targets sin usar 10 s y reintentan; si no alcanza, bajan MSAA (luego resolución) solo esa
  corrida. Antes salía ruido de colores en los pasillos toda la corrida. Los errores del renderer (`runtime_log_error`) salen
  por consola (5 de cada tipo). **Pruebas en paralelo: máximo 2** igual (gamescope se cuelga con más).
- **Efectos gráficos** (F1 › Graphics, solo ventana Vulkan): todos probados en el nivel 1. El mundo de Rengoku mide ~1000×
  el de SpongeBob (near 100, niebla de 64 000 a 768 000; `PSPRECOMP_FOG_LOG`), así que la oclusión ambiental escala por
  `kDepthWorldScale` = 1000 y pide un margen de 0.02 (la profundidad gruesa hacía "rugosos" los pisos planos);
  `PSPRECOMP_DEPTH_FX_SCALE` / `_BIAS` para afinar. **Light rays** se ocultó del menú: entra por cielo abierto y Rengoku es
  todo pasillos. Probar efectos: `gamescope --backend headless -- env -u WAYLAND_DISPLAY SDL_VIDEODRIVER=x11 ...` con
  `PSPRECOMP_SETTING_AT` y `PSPRECOMP_WINDOW_SHOT_AT=<n>,<n>,...` (dos o más = cuadros del juego, un `<archivo>_<n>.bmp`
  cada uno). **No correr más de 2 copias con gamescope a la vez**: con 3–5 salen imágenes corruptas y gamescope se cuelga.
- **Purgatorium Mode = multijugador ad hoc** (grupo `REN592US`). `sceLibFont` en `rengoku_font.cpp` (Roboto con
  stb_truetype; `PSPRECOMP_FONT_LOG`). Ad hoc: `sceNetAdhocctlConnect`, GetState/GetParameter/GetNameByAddr; el cuadro de
  mensaje pasa solo de Init a Visible. **PTP (TCP ad hoc) emulado** en `spongebob_adhoc.cpp` (2026-12-19): conexión hecha
  al llegar el Connect (como TCP; el juego conecta con 100 ms de plazo), go-back-N con ack acumulado, un hilo propio de red
  responde cada 1 ms. Las llamadas que esperan (`not_yet`) duermen el hilo y repiten la llamada (`wait_and_call_again` en
  `spongebob_profile.cpp`, que marca un cambio de hilo aunque vuelva el mismo); plazos a reloj real. GameMode (`Create/Join
  EnterGameMode`, master/replica) también, sin probar: el Purgatorium no lo usa (la batalla va por PDP, puerto 0x1F96).
  Probado con dos copias locales: forman grupo, entran a la batalla y se mandan ~6000 paquetes cada una; sin verificar a ojo
  que se vean (aparecen lejos). Prueba: `cp -r msr msA`, `PSPRECOMP_ADHOC=local PSPRECOMP_MEMORY_STICK=msA`, guion del J1
  `<menú>,3600-3610=0x2000,7200-7210=0x2000,7600-7610=0x2000` (Form new party, listo, combate) y del J2 en
  `PSPRECOMP_SEAT2_INPUT_SCRIPT` `<menú>,3600-3605=0x20,5000-5010=0x2000,5600-5610=0x2000,6800-6810=0x2000` (Join party),
  con `<menú>` = `1000-1010=0x8,1150-1155=0x8,1500-1510=0x2000,2600-2610=0x4000,2900-2905=0x40,3100-3110=0x2000`; la
  batalla empieza hacia el cuadro 8500. `PSPRECOMP_LOG_FILE` (y `PSPRECOMP_SEAT2_LOG_FILE`) separa el registro de cada copia.
- **Selector de pisos** (F1 › Game › Floor select, `host/rengoku_floor.*`): el "dónde estoy" del juego es
  `[0x0892F2B8] + 0x40` (`+0x04` escena, `+0x08` escena pedida, `+0x0C` torre, `+0x10` piso, `+0x14` sala,
  `+0x1C/+0x20/+0x24` adónde va el próximo fundido). Escenas: 2 caminando, 9 fundido, 7 → 6 otro piso (6 = historia de
  entrada, espera círculo), 5 → 4 otra torre, 8 cargar sala, 0xC terminal, 0xA/0xB/0xD-0xF menús. Puertas y terminal
  escriben el destino y piden la 9 (`0x088BCAA4`); la 9 lo compara con el lugar actual (`0x088BCAD8`). El selector hace lo
  mismo cuando la escena es 2 sin otra pedida. Torre 1: piso = índice de la tabla `0x0896C398` (archivos `0x840`–`0x851`,
  `0x864`): 0 Primordium, impares 1–15 = pisos 1–8 (`R2_F1_map*`), pares 2–16 = su sala del jefe (`R2_F1_boss`), 17 = prado
  de Beatrice (final), 18 = destino de la puerta tipo 11 (sin confirmar qué es). Torres 2–4 = H.E.A.V.E.N.-A/B/C, 33 pisos
  (índice i = piso i+1; jefe cada 11). `PSPRECOMP_FLOOR_LOG` imprime cada cambio; `PSPRECOMP_FLOOR_AT=<cuadro>:<torre>.<piso>,...`
  lo prueba en headless (probados 1.2, 1.3, 1.5, 1.15, 1.17, 1.18, 1.0 y 2.0 desde una partida nueva).
- **El robot y la partida** (`host/rengoku_game.*`, `game_view()`): el jugador es un `GRAM` dentro del estado
  (`[0x0892F2B8] + 0x2C0` = `0x08AB4300`): `+0x40` posición, `+0x4F8/+0x4FC` salud/máxima, `+0x584` puntero a su control
  (`0x08AAF848`, formato del juego), `+0xAB8` 1 = local / 2 = remoto, orientación u16 en `+0xB64/B66/B6A/B6C/B6E` (`+0xB62` es
  la copia suavizada que se dibuja). `PSPRECOMP_PLAYER_LOG`, `PSPRECOMP_RAM_DUMP=<cuadros>[:<carpeta>]`,
  `PSPRECOMP_POKE16=<cuadro>:<dir>=<valor>` para investigar. Co-op: `docs/COOP_STUDY.md` (solo estudio).
- **Controles** (`host/rengoku_controls.*`, F1 › Settings › Controls): `[Controls] WesternButtons` cambia círculo y cruz;
  `ModernControlScheme`, solo caminando: el stick izquierdo en x se vuelve strafe (R + izquierda/derecha del juego) y el
  derecho gira escribiendo la orientación (`CameraStickSpeed` % de vuelta por segundo). Se aplica en `write_pad` después
  de grabar: las grabaciones guardan el control crudo (reproducir con los mismos ajustes).
- **Discord, logros, temporizador** (`host/rengoku_discord.cpp`, `rengoku_achievements.cpp`, `rengoku_speedrun.cpp`, desde
  `rengoku_game_tick`): Discord muestra piso y salud; necesita una aplicación propia (CMake `CYBORGKITTY_DISCORD_APP_ID`,
  vacío = apagado; probar con `PSPRECOMP_DISCORD_IPC` y un Discord falso). 18 logros en `<datos>/achievements.txt`
  (`PSPRECOMP_ACHIEVEMENTS[_LOG]`): jefe vencido = llegar al piso impar siguiente. Temporizador: empieza al caminar,
  split por piso, termina en el prado de Beatrice; LiveSplit Server. Usar el selector de pisos marca la sesión como práctica
  (`game_mark_practice`): ni logros ni crédito de speedrun. Probado con `rengoku_run2.bin`: Awakening, Pride falls,
  splits y presencia con la salud.
- Falta: probar el multijugador a mano (y en línea con código de sala), el resto del juego; OSK interactivo.
