<div align="center">

<img src="docs/assets/cyborg-kitty.svg" alt="Cyborg Kitty — a cat head, half fur and half metal, with one glowing red robot eye" width="300">

# Cyborg Kitty

**Rengoku II: The Stairway to H.E.A.V.E.N.** (PSP · `ULUS-10127`), on its way to running natively on PC.<br>
The game's MIPS code is translated to C++ ahead of time and compiled for your CPU. No emulator, no JIT.

![Status](https://img.shields.io/badge/status-boots%2C%20in%20progress-orange)
![Platform](https://img.shields.io/badge/platform-Linux-informational)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![Vulkan](https://img.shields.io/badge/graphics-Vulkan-AC162C?logo=vulkan&logoColor=white)
[![License: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)
[![Built on Ocean Crab](https://img.shields.io/badge/built%20on-Ocean%20Crab-e8453c)](https://github.com/santiagoarce-rgb/OceanCrab)

[Status](#status) · [How it works](#how-it-works) · [Getting started](#getting-started) · [Roadmap](#roadmap) · [Credits](#credits)

</div>

---

## What is this?

Cyborg Kitty is a static recompilation of **Rengoku II**, a PSP game from my childhood. It began as a personal
challenge: get it running natively within a few days.

It is a fork of **[Ocean Crab](https://github.com/santiagoarce-rgb/OceanCrab)**, the SpongeBob's Truth or Square
recomp, and it reuses Ocean Crab's runtime:
- the PSPRecomp translator;
- the Vulkan renderer for the PSP's graphics chip;
- the SDL window and controls;
- SAS audio and the memory stick.

Ocean Crab itself is untouched. Everything specific to Rengoku II lives here, in `profiles/rengoku2`.

> [!IMPORTANT]
> This repository contains **no game code or assets**. You need your own copy of Rengoku II. The translated code
> is generated on your machine from your own decrypted EBOOT, and it is never shared.

## Status

🚧 **Day one: it boots.**

| Step | State |
|---|---|
| Decrypted EBOOT analysed (17,653 functions, 271 PSP system calls) | ✅ |
| Whole game translated to C++ (92 units) and compiled | ✅ |
| Own profile on Ocean Crab's runtime (`Rengoku2Native`) | ✅ |
| Kernel parts SpongeBob never used: semaphores, event flags, sleeping threads, async reads | ✅ |
| Boot: main thread, memory, first GE display lists, controller | ✅ |
| VFPU instructions the translator lacked: `vrnds`/`vrndf1` (random numbers), `vcrs.t`, `vdet.p` | ✅ |
| VBlank interrupt handler (the game counts frames there) | ✅ |
| Game archives (`DATA000–005.BIN`) | ✅ |
| Movies (`sceMpeg`: H.264 + ATRAC3plus in PSMF, decoded with FFmpeg) | ✅ |
| Music (`sceAtrac3plus`, FFmpeg) | ✅ |
| On-screen keyboard for the player's name (`PSPRECOMP_PLAYER_NAME`); other system dialogs close as cancelled | ✅ |
| Konami/Hudson logos → title screen → name → first level, menus | ✅ |
| Screen-copy glow effect (textures read from inside the screen) | ✅ |
| Fonts (`sceLibFont`), saving, the rest of the game, DLC | 🔜 |

## How it works

```
your EBOOT ──► psp_recomp ──► C++ (one function per guest function) ──► compiler ──► Rengoku2Native
                                                                                          │
                                         PSP system calls (threads, files, GE, audio) ◄───┘
                                         answered by the HLE runtime in profiles/rengoku2/host
```

The PSP's Allegrex CPU code becomes ordinary C++. When the game calls the PSP operating system, the runtime answers
instead ("high-level emulation"). For example, it opens files from your extracted disc and draws the GE command
lists with Vulkan.

## Getting started

> Linux only for now. You need the same tools as Ocean Crab: CMake 3.20+, Ninja, a C++20 compiler, Vulkan, SDL2 and
> `glslangValidator`.

### 1. Prepare your game files

```
profiles/rengoku2/original/
├── ULUS10127_EBOOT.ELF      ← your decrypted EBOOT
└── PSP_GAME/                ← extracted from your UMD image
    └── USRDIR/ …
```

### 2. Build the translator

```bash
git clone https://github.com/santiagoarce-rgb/CyborgKitty.git
cd CyborgKitty
cmake -S . -B out/kitty -G Ninja -DCMAKE_BUILD_TYPE=Release -DPSPRECOMP_PROFILE=rengoku2 -DPSPRECOMP_NATIVE_CPU=ON
cmake --build out/kitty --target psp_recomp
```

### 3. Translate your EBOOT

```bash
./out/kitty/psp_recomp profiles/rengoku2/original/ULUS10127_EBOOT.ELF \
    --auto profiles/rengoku2/generated 0x08804000 0x4000
```

This takes about 5 seconds and writes about 35 MB of C++ in 92 units. Then configure again so CMake picks them up:

```bash
cmake -S . -B out/kitty
cmake --build out/kitty
```

The first build of the generated code takes about 4 minutes on a 16-thread CPU.

### 4. Run

```bash
./out/kitty/profiles/rengoku2/Rengoku2Native \
    --eboot profiles/rengoku2/original/ULUS10127_EBOOT.ELF --game-dir profiles/rengoku2/original
```

Saves go to `~/.local/share/oceancrab/rengoku2-memstick`, apart from Ocean Crab's. The F1 menu (graphics, audio,
controls) comes from Ocean Crab.

## Roadmap

1. **Run it right**: finish the VFPU, read the game's archives, and get from boot to the title screen and gameplay.
2. **Complete from the start**: movies, music, fonts, save data and the DLC.
3. **Make it nice**: high resolution, widescreen, 60 FPS, controller remapping (much of it already comes from
   Ocean Crab's renderer).

## Credits

- **[Ocean Crab](https://github.com/santiagoarce-rgb/OceanCrab) / PSPRecomp**: the translator and the runtime this
  project stands on.
- The renderer, SDL layer and SAS audio come, through Ocean Crab, from
  [elmasas/lcs-recomp](https://github.com/elmasas/lcs-recomp) (MIT).
- [PPSSPP](https://github.com/hrydgard/ppsspp): the reference for how the PSP's system calls behave (no code copied).

Rengoku II is © its respective owners. This is a non-commercial fan preservation project, not affiliated with or
endorsed by them.
