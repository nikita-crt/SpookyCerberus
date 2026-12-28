<div align="center">

<img src="docs/assets/spooky-cerberus.svg" alt="Spooky Cerberus — three small ghostly dog heads standing on a red toy brick under a crescent moon" width="300">

# Spooky Cerberus

**LEGO Harry Potter: Years 1-4** (PSP · `ULUS-10500`), on its way to running natively on PC.<br>
The game's MIPS code is translated to C++ ahead of time and compiled for your CPU. No emulator, no JIT.

![Status](https://img.shields.io/badge/status-reaches%20gameplay-yellow)
![Platform](https://img.shields.io/badge/platform-Linux-informational)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![Vulkan](https://img.shields.io/badge/graphics-Vulkan-AC162C?logo=vulkan&logoColor=white)
[![License: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)
[![Crab Recomps](https://img.shields.io/badge/Crab%20Recomps-PSP-e8453c)](https://github.com/topics/crab-recomps)
[![Built on Cyborg Kitty](https://img.shields.io/badge/built%20on-Cyborg%20Kitty-b0306a)](https://github.com/nikita-crt/CyborgKitty)

[Status](#status) · [Screenshots](#screenshots) · [How it works](#how-it-works) · [Building from source](#building-from-source) · [Roadmap](#roadmap) · [Credits](#credits)

</div>

---

## What is this?

Spooky Cerberus is a static recompilation of the PSP version of **LEGO Harry Potter: Years 1-4**.

It was the first video game I ever played. It came on my brother's PSP, and when he gave me the console it was
the only game on it. Years later the game was remastered, but the PSP version was left out. This project is my way
of giving that version the respect it deserves.

It started as a challenge: a recomp in less than a day. It is a fork of
**[Cyborg Kitty](https://github.com/nikita-crt/CyborgKitty)** (Rengoku II), which in turn is a fork of
**[Ocean Crab](https://github.com/nikita-crt/OceanCrab)** (SpongeBob's Truth or Square). It reuses their runtime:
- the PSPRecomp translator;
- the Vulkan renderer for the PSP's graphics chip;
- the SDL window, the F1 menu and controls;
- SAS audio and the memory stick.

Everything specific to LEGO Harry Potter lives in `profiles/legohp`. Ocean Crab and Cyborg Kitty are untouched.

> [!IMPORTANT]
> This repository contains **no game code or assets**. You need your own copy of the game. The translated code is
> generated on your machine from your own decrypted EBOOT, and it is never shared.

## Status

🚧 **Day one: it boots to the menus.**

| Step | State |
|---|---|
| Decrypted EBOOT analysed (a PRX with blank section names: the module info is found from the first segment) | ✅ |
| Whole game translated to C++ (117 units, 185 PSP system calls) and compiled | ✅ |
| Kernel parts the earlier games never used: lightweight mutexes, thread status, `sceKernelTerminateThread` | ✅ |
| SAS audio: raw PCM voices, grain and output mode | ✅ |
| Graphics: GE signals (SIGNAL + END pairs and the game's signal callback), stall addresses | ✅ |
| Double buffering where the game flips after the VBlank | ✅ |
| Language select, autosave notice, legal screen, game select (Hogwarts in 3D) | ✅ |
| Memory stick: free space check (GETSIZE), autoload and autosave | ✅ |
| Intro movie (`.fmv`, decoded by the game itself and drawn by the GE) | ✅ |
| New Game: the first level (Privet Drive) is playable, Harry walks and collects studs | ✅ |
| The rest of the game (only the first minutes have been tried) | 🔜 |

## Screenshots

<p align="center">
  <img src="docs/assets/screenshots/language.png" width="32%" alt="Language select: English, Français, Español">
  <img src="docs/assets/screenshots/autosave.png" width="32%" alt="The autosave notice, a purple scroll with golden corners">
  <img src="docs/assets/screenshots/game-select.png" width="32%" alt="Game 1 and Game 2, New Game, in front of Hogwarts at night">
</p>
<p align="center">
  <img src="docs/assets/screenshots/privet-drive.png" width="49%" alt="Privet Drive: Harry, Dudley and Aunt Petunia in the Dursleys' house, with the tutorial text about moving">
  <img src="docs/assets/screenshots/privet-drive-walk.png" width="49%" alt="Harry walking down the Dursleys' hallway, 1,000 studs on the counter">
</p>
<p align="center">
  <img src="docs/assets/screenshots/launcher.png" width="49%" alt="The launcher: Spooky Cerberus's logo, a red Build button with toy-brick studs, the game's music">
  <img src="docs/assets/screenshots/launcher-history.png" width="49%" alt="The museum's History page: what is on the UMD">
</p>

## How it works

```
your EBOOT ──► psp_recomp ──► C++ (one function per guest function) ──► compiler ──► LegoHPNative
                                                                                         │
                                        PSP system calls (threads, files, GE, audio) ◄───┘
                                        answered by the HLE runtime in profiles/legohp/host
```

The PSP's Allegrex CPU code becomes ordinary C++. When the game calls the PSP operating system, the runtime answers
instead ("high-level emulation"). For example, it reads `legoharrypotterpsp.fib` from your extracted disc and draws
the GE command lists with Vulkan.

## Building from source

> Linux only for now. You need CMake 3.20+, Ninja, a C++20 compiler, Vulkan, SDL2 and `glslangValidator`.
> There is also a launcher (CMake `-DRENGOKU_LAUNCHER=ON`), in the style of Ocean Crab's and Cyborg Kitty's: it takes
> your disc image and decrypted EBOOT, builds the game, plays the game's music and has a museum: History, every 3D
> model (to turn around and export for Blender), the 50 cutscenes with their sound, and your own scans. The formats
> are in `docs/formats/legohp.md`. Packaged, it is `SpookyCerberus-x86_64.AppImage` (Linux) or
> `SpookyCerberus-Setup.exe` (Windows), from the
> [releases](https://github.com/nikita-crt/SpookyCerberus/releases) once there is one: nothing from the game
> is inside, it compiles your own copy.

### 1. Prepare your game files

The EBOOT on the disc is encrypted. [PPSSPP](https://www.ppsspp.org/download/) can save a decrypted copy: tick
**Settings > Tools > Developer tools > Dump decrypted EBOOT.BIN on game boot**, start the game, and it appears as
`ULUS10500.BIN` under `PSP/SYSTEM/DUMP`.

```
profiles/legohp/original/
├── ULUS10500_EBOOT.ELF      ← your decrypted EBOOT
└── PSP_GAME/                ← extracted from your UMD image
    └── USRDIR/ …
```

### 2. Build the translator

```bash
git clone https://github.com/nikita-crt/SpookyCerberus.git
cd SpookyCerberus
cmake -S . -B out/spooky -G Ninja -DCMAKE_BUILD_TYPE=Release -DPSPRECOMP_PROFILE=legohp -DPSPRECOMP_NATIVE_CPU=ON
cmake --build out/spooky --target psp_recomp
```

### 3. Translate your EBOOT

```bash
./out/spooky/psp_recomp profiles/legohp/original/ULUS10500_EBOOT.ELF \
    --auto profiles/legohp/generated 0x08804000 0x4000
```

Then configure again so CMake picks up the generated units, and build:

```bash
cmake -S . -B out/spooky
cmake --build out/spooky --target LegoHPNative
```

### 4. Run

```bash
./out/spooky/profiles/legohp/LegoHPNative \
    --eboot profiles/legohp/original/ULUS10500_EBOOT.ELF --game-dir profiles/legohp/original
```

Saves go to `~/.local/share/spookycerberus/memstick` (`PSPRECOMP_MEMORY_STICK=<folder>` to use another one).
F1 opens the settings menu.

## Roadmap

1. **Run it right**: get past the loading screen after New Game, movies, then the whole story.
2. **Launcher and museum**: pick your ISO, build, play, and browse the game's files, like Ocean Crab and Cyborg Kitty.
3. **Make it nice**: high resolution, widescreen, 60 FPS, controller remapping, and maybe local co-op (the game has
   drop-in co-op on other consoles).

## Crab Recomps

Spooky Cerberus is part of **[Crab Recomps](https://github.com/topics/crab-recomps)**, a family of static PSP recompilations built on Ocean Crab's runtime:

- **[Ocean Crab](https://github.com/nikita-crt/OceanCrab)** — *SpongeBob's Truth or Square*
- **[Cyborg Kitty](https://github.com/nikita-crt/CyborgKitty)** — *Rengoku II: The Stairway to H.E.A.V.E.N.*
- **Spooky Cerberus** — *LEGO Harry Potter: Years 1-4* (this repo)
- **[Gay Unicorn](https://github.com/nikita-crt/GayUnicorn)** — *Peggle*

## Credits

- **[Cyborg Kitty](https://github.com/nikita-crt/CyborgKitty)** and **[Ocean Crab](https://github.com/nikita-crt/OceanCrab) / PSPRecomp**:
  the translator and the runtime this project stands on.
- The renderer, SDL layer and SAS audio come, through Ocean Crab, from
  [elmasas/lcs-recomp](https://github.com/elmasas/lcs-recomp) (MIT).
- [PPSSPP](https://github.com/hrydgard/ppsspp): the reference for how the PSP's system calls behave (no code copied).

LEGO Harry Potter: Years 1-4 is © TT Games, The LEGO Group and Warner Bros. Entertainment. Harry Potter is © J.K.
Rowling and Warner Bros. This is a non-commercial fan preservation project, not affiliated with or endorsed by them.
