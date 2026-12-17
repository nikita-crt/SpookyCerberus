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

## Estado (2026-12-17)

Arranca: crea su hilo principal, reserva memoria, manda las primeras listas del GE y lee el control. Se detiene en
el primer `vrnds` (VFPU sin traducir). Faltan en el traductor: `vrnds`/`vrndf1` (azar; 158 sitios, partículas) y
`vcrs.t` (producto cruz, 2 sitios). Después: archivos DATA, `sceMpeg`, `sceAtrac3plus`, `sceLibFont`, `sceUtility`.
