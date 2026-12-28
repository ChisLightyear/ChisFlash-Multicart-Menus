# ChisFlash Multicart Menus

[English](README.md) | [简体中文](README.zh-CN.md)

Seven GBA multicart menus for ChisFlash: **LK, LK Waterline, NS, NS Lite, Nindows XP, Nindows 95, and nacOS**.

[Previews](#previews) · [Download menus](https://github.com/ChisLightyear/ChisFlash-Multicart-Menus/releases)

## Menu selection

This repository contains source code, required assets, and build files for all seven menus. Download compiled menu ROMs from [Releases](https://github.com/ChisLightyear/ChisFlash-Multicart-Menus/releases).

| Directory | Menu | Features | Release file |
|---|---|---|---|
| `LK/` | LK | Classic list interface for traditional multicart layouts | `lk_multimenu.gba` |
| `LK-WL/` | LK Waterline | Classic list interface with fragmented block mapping on compatible hardware | `wl_magic_menu.gba` |
| `NS/` | NS | Covers, settings, light/dark themes, capacity display, and switchable Chinese/English UI | `menu_NS.gba` |
| `NS-Lite/` | NS Lite | Simplified layout with light/dark themes and switchable Chinese/English UI | `menu_NSLite.gba` |
| `Nindows-XP/` | Nindows XP | Retro desktop UI (Bliss wallpaper, boot chime, dual-column Start menu), covers, bilingual UI | `menu_NindowsXP.gba` |
| `Nindows-95/` | Nindows 95 | Classic teal desktop UI (boot animation & chime, 3D Start menu), covers, bilingual UI | `menu_Nindows95.gba` |
| `nacOS/` | nacOS | Classic Aqua desktop UI (boot chime, menu bar, Dock, traffic-light dialogs), covers, bilingual UI | `menu_nacOS.gba` |

Choose a menu that matches your cartridge hardware and existing image layout. Fragmented mapping requires compatible hardware and tools. LK and LK Waterline share the classic interface; their main difference is the supported image layout and mapping method.

NS, NS Lite, Nindows XP, Nindows 95, and nacOS share persistent NOR settings (language, sound, and theme flags where applicable). The three retro desktop menus encode their startup chime and UI effects as 4-bit IMA-ADPCM and link with `sniprintf` and `--gc-sections` to leave ~69–72 KiB for cover packs.

## Download and use

Download an individual menu or bundle from [Releases](https://github.com/ChisLightyear/ChisFlash-Multicart-Menus/releases), then import or update it using a compatible ChisFlash client or multicart builder.

Menu ROMs contain no games. To update an existing cartridge, use the tool's menu-update function. Do not flash a standalone menu ROM as though it were a complete multicart image.

The NS and retro desktop menus also read Ausar CHDR game lists and show covers imported on compatible Waterline cartridges. On a cartridge running firmware with menu filename support, copy a menu ROM over USB to replace the installed menu. The cartridge displays it as `menu.gba`.

## Build

Install devkitPro, devkitARM, and libgba. In a terminal configured for the toolchain, run:

```sh
make
```

To build one menu, specify `LK`, `LK-WL`, `NS`, `NS-Lite`, `Nindows-XP`, `Nindows-95`, or `nacOS`, for example:

```sh
make Nindows-XP
```

Output files are written to the corresponding subdirectory under `.build/`.

## Startup compatibility fix

`v2026.11.09-r3` gives all menus a complete startup cleanup: stop interrupts, DMA, and timers, then use the BIOS to clear IWRAM/EWRAM and reset hardware state before entering the game. Cartridge mapping and SRAM saves are preserved. This fixes the iQue Metroid: Zero Mission build freezing at its health advisory screen, while retaining the Mario Kart and Gunstar Super Heroes fixes.

LK and LK Waterline also use faster font rendering and a glyph-index cache. Key presses are sampled during VBlank and retained while a page is being redrawn. In mGBA comparisons using the same Chinese list, up/down redraws fell from 7 to 3 frames (about 50 ms), and full-page redraws from 19 to 6 frames (about 100 ms), with identical final pixels. Repeated presses approximately 100 ms apart passed up/down, page-boundary, and wraparound checks.

The original four menus were tested with a functional 01G Verilog model, mGBA, and a real GBA BIOS dump, successfully reaching a Mario Kart race and playable stages in Gunstar Super Heroes and iQue Metroid: Zero Mission. Traditional, WL, and universal mapping startup combinations, as well as recovery after a failed launch, were also checked.

## License

Menu code retains the **GNU GPL v3** license; see [LICENSE](LICENSE) and the license files in each menu directory. Fonts and other assets retain their respective licenses and credits.

## Previews

Actual mGBA captures of the released menus, using demonstration titles and original pixel-art covers. These are emulator screenshots, not hardware photographs. The native 240 × 160 frames are enlarged by an integer scale factor.

| LK | LK Waterline |
|---|---|
| ![LK with bilingual demo titles](previews/lk.png) | ![LK Waterline classic list interface](previews/lk-wl.png) |
| **NS (Light / EN)** | **NS (Dark / ZH)** |
| ![NS English interface with demo covers](previews/ns-en.png) | ![NS dark mode Chinese interface with demo covers](previews/ns-dark.png) |
| **NS Lite (Light / ZH)** | **NS Lite (Dark / ZH)** |
| ![NS Lite Chinese interface with covers](previews/ns-lite.png) | ![NS Lite dark mode Chinese interface with demo covers](previews/ns-lite-dark.png) |
| **Nindows XP** | **Nindows 95** |
| ![Nindows XP retro desktop Chinese interface with demo covers](previews/nindows-xp.png) | ![Nindows 95 teal desktop Chinese interface with demo covers](previews/nindows-95.png) |

**NS Chinese interface (Light)**

<img src="previews/ns-zh.png" alt="NS Chinese interface with demo covers" width="480">

**nacOS**

<img src="previews/nacos.png" alt="nacOS Aqua desktop Chinese interface with demo covers" width="480">

## Acknowledgements

Special thanks to **[Lesserkuma](https://github.com/Lesserkuma)**, author of the original **[GBA Multi Game Menu](https://github.com/Lesserkuma/GBA_MultiMenu)** on which this project is based, and to **[ZaindORp / orzgithub](https://github.com/orzgithub)** for extending and maintaining **[GBA_MultiMenu_extended](https://github.com/orzgithub/GBA_MultiMenu_extended)**.

This project builds on their work with ChisFlash adaptations, additional interfaces, and compatibility fixes. Original credits and licenses are retained. Thank you to the original authors and open-source contributors.
