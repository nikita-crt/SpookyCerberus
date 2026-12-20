# Spooky Cerberus — guía para Claude

Recompilación estática (AOT) de **LEGO Harry Potter: Years 1-4** (PSP, `ULUS10500`, módulo `LEGOHarryPSP`). Es un
**fork de Cyborg Kitty** (Rengoku II, `/home/arce/projects/CyborgKitty`), que a su vez es fork de **Ocean Crab**
(SpongeBob, `/home/arce/projects/psp-recomp/PSPRecomp`): el traductor PSPRecomp, el renderer Vulkan, la ventana SDL,
el menú F1, el audio SAS y la tarjeta de memoria vienen de ahí.

## Reglas

- **Ni Ocean Crab ni Cyborg Kitty se tocan.** Todo lo de LEGO Harry Potter va aquí. El remoto `cyborgkitty` es solo
  para traer cambios suyos si el usuario lo pide.
- **Explicar antes de tocar el codegen** (`tools/codegen_main.cpp`, `src/program_analysis.cpp`, `src/decoder.cpp`,
  `include/psprecomp/allegrex_context.hpp`) y esperar visto bueno.
- Commits chicos, Conventional Commits.
- **No subir** `profiles/legohp/original/` (ISO extraída, EBOOT descifrado), `profiles/legohp/generated/`, `out/`,
  dumps ni `psp_report_*.csv` (salen del EBOOT): son del juego (copyright). Ya están en `.gitignore`.
- Responder en español; el usuario no es programador: explicar sin jerga, código legible.
- PPSSPP es solo **referencia** de comportamiento (GPL): no copiar su código.
- `NOTES.md` es la bitácora: añadir ahí lo que se descubra.

## Compilar y correr

```bash
cmake -S . -B out/spooky -G Ninja -DCMAKE_BUILD_TYPE=Release -DPSPRECOMP_PROFILE=legohp -DPSPRECOMP_NATIVE_CPU=ON
TMPDIR=$PWD/out/tmp cmake --build out/spooky --target LegoHPNative -j12   # /tmp (tmpfs) se llena con las units
# corpus (tras cambiar el codegen o el EBOOT; 117 units):
./out/spooky/psp_recomp profiles/legohp/original/ULUS10500_EBOOT.ELF --auto profiles/legohp/generated 0x08804000 0x4000
./out/spooky/profiles/legohp/LegoHPNative --eboot profiles/legohp/original/ULUS10500_EBOOT.ELF \
    --game-dir profiles/legohp/original
```

Pruebas headless: `SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy PSPRECOMP_NO_FRAME_PACING=1 PSPRECOMP_DISCORD=0
PSPRECOMP_CONFIG=/dev/null PSPRECOMP_MEMORY_STICK=<carpeta del scratchpad>` y **`timeout -s KILL`** (el programa no
sale con SIGTERM). Capturas: `PSPRECOMP_WINDOW_SHOT=<bmp> PSPRECOMP_WINDOW_SHOT_AT=<n,...>` (con un solo cuadro el
archivo no lleva sufijo). Llegar al menú de partidas: `PSPRECOMP_INPUT_SCRIPT=400-405=0x4000,1500-1505=0x4000,2500-2505=0x4000`
(idioma, aviso de autoguardado, legales); `3500-3505=0x4000` empieza New Game (película de intro y luego carga).

## Datos del juego

- ISO del usuario: `/mnt/BIG_GAMES/ROMS/PSP/LegoHarryPotter DUMP/`. EBOOT descifrado con PPSSPP (config temporal,
  `[General] DumpFileTypes = 3`, backend Vulkan en `gamescope --backend headless`): SHA-1 `2a818c70…`.
- Es un PRX (tipo 0xFFA0) con los nombres de sección en blanco: el module info sale del primer segmento
  (`src/elf32.cpp`). Entrada `0x08804108`, `.text` `0x08804000–0x089A9AC4`, imagen hasta `0x08B14940`; la arena de
  memoria empieza en `0x08B16000` (`[0x08B15000,0x08B16000)` es del host).
- `USRDIR/legoharrypotterpsp.fib` (559 MB) tiene casi todo; `cutscenes/*.fmv` los decodifica el propio juego (no hay
  sceMpeg) y los dibuja con el GE; `music/*.at3`.
- `PSPRECOMP_MISSING_HLE=1` lista los imports sin HLE y sale (hoy: ninguno).

## Dónde está cada cosa

| Ruta | Qué es |
|---|---|
| `profiles/legohp/host/spongebob_profile.cpp` | HLE heredado (hilos, IO, GE, audio, display). GE: pares SIGNAL+END, callbacks de `sceGeSetCallback`, stall address, cola de listas |
| `profiles/legohp/host/legohp_kernel.inc` | Kernel que los otros juegos no usaban: LwMutex, ReferThreadStatus, TerminateThread, IoLseekAsync… |
| `profiles/legohp/host/rengoku_kernel.inc` | Kernel heredado de Cyborg Kitty (semáforos, event flags, async, UMD…) |
| `profiles/legohp/host/spongebob_sas.cpp` | SAS con voces PCM (SetVoicePCM), grain y output mode |
| `profiles/legohp/host/spongebob_savedata.cpp` | Tarjeta de memoria; GETSIZE (modo 22): `neededKB`/`overwriteKB` = lo que **falta** (0 = cabe) |
| `profiles/legohp/host/ge_gpu_backend_vulkan.cpp` | Renderer; muestra el buffer en pantalla aunque no se dibuje en ese cuadro (el juego cambia de buffer después del VBlank) |
| `profiles/legohp/host/rengoku_*.cpp` | Módulos de Rengoku (pisos, logros, speedrun, controles): inertes, por quitar o adaptar |
| `profiles/legohp/launcher/` | Launcher (CMake `-DRENGOKU_LAUNCHER=ON`, binario `SpookyCerberus`): disco `ULUS10500`, EBOOT por SHA-256, colores de ladrillo (rojo/amarillo/azul, `studs()`/`brick()` en `main.cpp`), música de `USRDIR/music/*.at3` (`loose_music`), History propia (`history.cpp`). **Models** lee el `.fib` (`fib.*`: índice, hash, descompresor) y los `.bfnmdl`/`.btga` (`fnmdl.*`), formatos en `docs/formats/legohp.md`; `SPOOKYCERBERUS_SHOT_MODELS=<nombre>` lo abre en headless. **Movies**: las 50 cinemáticas `cutscenes/*.fmv` por año (`fmv.*`, decodificador propio de video tipo JPEG + IMA ADPCM, sin FFmpeg; `find_cutscenes` en `catalog.cpp`), también de fondo; `SPOOKYCERBERUS_MOVIE=<archivo.fmv>` la reproduce. Lo demás que viene de Cyborg Kitty y lee su archivo DATA (sonidos, texto, texturas, Unused) sigue oculto. Probar: `SPOOKYCERBERUS_DATA=<carpeta>` con `game/PSP_GAME` y `game/EBOOT.ELF` como enlaces, `SPOOKYCERBERUS_SHOT=<bmp>`, `_SHOT_SCALE`, `_SHOT_MUSEUM=1`, `_SHOT_HISTORY=<capítulo>`; `--build`/`--play` desde la terminal. El `cmake --install` de `out/launcher` va a `usr/local` |

Diagnóstico propio: `PSPRECOMP_GE_CALLBACK_LOG`, `PSPRECOMP_GPU_BATCH_LOG=<n>`, `PSPRECOMP_TARGET_LOG`,
`PSPRECOMP_PRESENT_LOG`, `PSPRECOMP_RAM_DUMP=<cuadro>[:<carpeta>]` (también vuelca la VRAM), `PSPRECOMP_POKE16`.
El resto de variables `PSPRECOMP_*` son las de Ocean Crab (ver su `CLAUDE.md`).

## Estado (2026-12-19)

Bootea: idioma → aviso de autoguardado → legales → menú de partidas (Hogwarts en 3D); guarda y carga. **Se congela en
la pantalla de carga después de New Game** (el usuario lo vio jugando). La película de intro se dibuja pero no se ha
visto en una captura: el contador de cuadros se detenía (arreglado a medias: `ge_gpu_backend_touched_display_last_frame`).
