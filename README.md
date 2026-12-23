This is an AI port of Portal to the 3DS. Completely made by Gemini Neon. Made this so a kid who will play the 3ds I have can try out this game. I played it all the way through. If there are any other issues try requesting it here.

Download the files as zip, extract them, then follow the instructions below.



# Portal4Da3DS — Unofficial Engine Port & Asset-Free Converter

Play **Portal** on the original **Nintendo 3DS** (and 2DS / New 3DS) using assets converted directly from **your own Steam installation of Portal**.

> **Asset-Free Repository:** No copyrighted Valve assets (maps, textures, models, audio, videos, logos, or icons) are included in this repository. Everything — including the 3DS HOME Menu icon, banner, banner audio, main menu logo, and Valve intro video — is extracted directly from your own Steam copy of Portal at convert time.

---

## Quick Start (Windows)

1. *(Optional, for Valve intro video/audio & banner audio)* Make sure **`ffmpeg`** is either:
   - placed in `dist\tools\ffmpeg.exe`, **or**
   - installed on your Windows `PATH` (`winget install Gyan.FFmpeg`).
   *(Note: `ffmpeg.exe` is not committed directly because GitHub enforces a 100 MB per-file limit. Without `ffmpeg`, the converter still builds the entire playable game cleanly.)*
2. Run [`dist/PortalConverter.exe`](dist/PortalConverter.exe).
   - Auto-detects your Steam Portal installation (or click **Browse...** to select `...\steamapps\common\Portal`).
   - Choose texture quality (**Medium 128px** recommended for Original 3DS; **Low 64px** for extra headroom).
   - Click **Convert & Build**.
3. Copy the output to your 3DS:
   - Copy the contents of **`Portal3DS_Output\SD\`** to the root of your 3DS SD card (so you have `sdmc:/3ds/Portal3DS/...`).
   - Install **`Portal3DS_Output\Portal3DS.cia`** using **FBI** (or launch `Portal3DS.3dsx` from the Homebrew Launcher).
   - For audio, ensure `sdmc:/3ds/dspfirm.cdc` is dumped (Rosalina Menu → Miscellaneous options → Dump DSP firmware).

### Command-Line Usage
```bat
dist\PortalConverter.exe --portal "C:\Program Files (x86)\Steam\steamapps\common\Portal" --out "C:\Portal3DS_Output" --tex 128
```
Optional flags: `--tex 64|128|256`, `--advanced`, `--map testchmb_a_00`, `--nocia`.

---

## Repository Layout

| Path | Description |
| :--- | :--- |
| `converter/` | C# Windows converter (`converter/build.bat` builds `dist/PortalConverter.exe` using built-in .NET Framework 4.x `csc.exe`). |
| `engine/` | Native Nintendo 3DS ARM11 / PICA200 C engine (`engine/build.bat` builds `Portal3DS.elf` & `Portal3DS.3dsx`). |
| `dist/` | Ready-to-run asset-free converter (`PortalConverter.exe`), prebuilt engine (`engine/`), and packaging tools (`tools/bannertool.exe`, `tools/makerom.exe`). |
| `tools/` | Helper scripts. |

---

## Features & Controls

- **60 FPS Default** (30 / 60 FPS toggle in Options), 60 Hz substepped physics, BSP PVS culling, AABB frustum culling, and stereoscopic 3D slider support.
- **See-Through Portals** using PICA200 hardware 8-bit stencil masking (toggleable in Options).
- **Full Campaign**: Test Chambers `00`–`19`, Escape `E0`–`E2`, GLaDOS fight, ending & cake room cutscenes, and `"Still Alive"` end credits.
- **Multiple Control Schemes** (switchable in-game via Options or touch `CTRL`):
  - **Classic (Default):** Circle Pad move, ABXY look, L/R portals, D-Pad Up Jump / Down Crouch / Left & Right Use (or touch buttons).
  - **Touch Camera Look**, **Gyro + ABXY Aim**, **New 3DS C-Stick**, and **Lefty Touch Look**.
- **Pause Menu (`START`):** Resume, Reset Chamber, Save/Load (Autosave + 3 manual slots), Options, Save & Exit.

---

## Building from Source

- **Windows Converter (`converter/`):** Run `converter\build.bat` (uses the built-in Windows .NET Framework 4.x `csc.exe` — no Visual Studio required).
- **3DS Engine (`engine/`):** Requires `devkitARM`, `libctru`, `citro3d`, `picasso`, `bin2s`, and `3dsxtool`. Run `engine\build.bat`.

---

## Disclaimer

This is an unofficial fan-made engine port and conversion tool. **Portal**, **Valve**, **Aperture Science**, and all game assets are trademarks/copyrights of Valve Corporation. You must own a legal copy of Portal to use this tool.
