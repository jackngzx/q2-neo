<p align="center">
  <img alt="Q2 Neo — Music-first independent fork of Q2 Pod by DiamondBond. Custom firmware for Shanling Q2" src="assets/banner.png" width="100%">
</p>

<p align="center">
  <a href="https://github.com/jackngzx/q2-neo/releases"><img alt="Release" src="https://img.shields.io/github/v/release/jackngzx/q2-neo?style=flat-square&color=2F6FDE" height="24"></a>
  <a href="#install"><img alt="Install" src="https://img.shields.io/badge/install-2F6FDE?style=flat-square" height="24"></a>
  <a href="docs/building.md"><img alt="Building" src="https://img.shields.io/badge/building-3D424B?style=flat-square" height="24"></a>
  <a href="docs/changelog.md"><img alt="Changelog" src="https://img.shields.io/badge/changelog-3D424B?style=flat-square" height="24"></a>
  <a href="https://github.com/DiamondBond/q2-pod"><img alt="Upstream Q2 Pod" src="https://img.shields.io/badge/upstream%20q2--pod-3D424B?style=flat-square" height="24"></a>
</p>

> [!NOTE]
> **Q2 Neo** is an independent, music-focused fork of [DiamondBond/q2-pod](https://github.com/DiamondBond/q2-pod) (GPLv3), built on Shanling Q2 stock firmware V1.36. All core firmware plumbing, theme engine foundations, audio/codec patches, and Classic/Minimal themes originate from Q2 Pod. The **Neo** theme's design and UI are heavily inspired by [ssarkisy/RockWheel](https://github.com/ssarkisy/RockWheel). Please report Q2 Neo issues here rather than upstream.

> [!IMPORTANT]
> **Purely for music — not a feature-parity fork:** Feature additions and requests must be deliberate and adhere to Q2 Neo's music-only focus. Do not expect feature parity with upstream [Q2 Pod](https://github.com/DiamondBond/q2-pod).

## Highlights

- **Neo Interface:** Flat, high-contrast default theme (*Minimal* and byte-identical *Classic* also included) with **Light / Dark / Auto** modes, **Multicolor** section accents + 13 single tones with live swatches, **Tinted Background**, **Dynamic Cover Colors** on Now Playing, redesigned Neo battery pill, and an **At a Glance** lock screen.
- **Unified Settings Hub & Linger Guide:** One flat 13-row **Settings** hub (*Music*, *Interface*, *Connections*, *Device*) with native toggle switches, checkmark pickers, and a non-shrinking **Settings Guide** overlay that appears after lingering 1.5 s on any option.
- **Fast Incremental Library Scan:** **Quick Library Scan** diffs your card against a compact file-signature manifest to skip unchanged files and preserve **Recently Added** order; **Automatic Update** scans automatically on USB disconnect or SD insertion with zero prompts.
- **Library & Cover Flow Ergonomics:** Inline `Sort By` row on Albums, Songs, and Playlists (natural A–Z ignoring *The / A / An*), **Album Detail** view with cover header and numbered tracks, and chronological **Artists** 3D Cover Flow.
- **Now Playing, Queue & Wheel Controls:** Single-press **Centre** cycles *Volume → Scrubber → Speed → Large Cover → Live Lyrics*; unified full-screen **Now Playing Options** (`⋯` or hold), always-accessible **Structured Up Next**, and **5 customizable button holds**.
- **4-Row Touch QWERTY Keyboard:** Full touch keyboard (`lower`, `upper`, `123`, `sym`, plus Pinyin) shaped for the Q2's bottom bezel and themed across Light, Dark, and Tinted modes.
- **Audiophile Core Included:** Gapless FLAC/MP3/AAC/Opus/Ogg & USB DAC, Crossfade, 30-band Parametric EQ + AutoEQ, ReplayGain, DSD & DAC filters, built-in **TIDAL**, **Internet Radio**, **Podcasts**, **`.m4b` Audiobooks**, lyrics/cover matching, Last.fm/ListenBrainz scrobbling, Wi-Fi File Transfer, Custom Boot Logos, and OTA **Network Update**.

| Albums (Light Tinted) | Now Playing (Cover Colors) | Colour Picker |
| :---: | :---: | :---: |
| ![Albums](assets/screenshots/neo-albums-light.png) | ![Now Playing — Cover Colors](assets/screenshots/neo-np-dark.png) | ![Colour Picker](assets/screenshots/neo-colour-picker.png) |

| Settings Hub | Now Playing Options | QWERTY Keyboard |
| :---: | :---: | :---: |
| ![Settings Hub](assets/screenshots/neo-settings-hub.png) | ![Now Playing Options](assets/screenshots/neo-np-options.png) | ![QWERTY Keyboard](assets/screenshots/neo-keyboard-dark.png) |

<details>
<summary>More screenshots (Album Detail, Dark mode, Linger Settings Guide, Structured Up Next, Light Now Playing)</summary>

| Album Detail | Albums (Dark) | Now Playing (Light) |
| :---: | :---: | :---: |
| ![Album Detail](assets/screenshots/neo-album-detail.png) | ![Albums Dark](assets/screenshots/neo-albums-dark.png) | ![Now Playing Light](assets/screenshots/neo-np-light.png) |

| Settings Guide | Structured Up Next | QWERTY (Light) |
| :---: | :---: | :---: |
| ![Settings Guide](assets/screenshots/neo-settings-guide.png) | ![Structured Up Next](assets/screenshots/neo-up-next.png) | ![QWERTY Light](assets/screenshots/neo-keyboard-light.png) |

</details>

## Q2 Neo vs. Q2 Pod

Both firmwares share the same core audiophile foundation (gapless playback, 30-band PEQ + AutoEQ, ReplayGain, Crossfade, TIDAL, Internet Radio, Podcasts, `.m4b` Audiobooks, lyrics/cover matching, scrobbling, and OTA updates), but take different directions in design and scope.

| Area | Q2 Pod | Q2 Neo |
| :--- | :--- | :--- |
| **Philosophy & Scope** | Full all-in-one platform: **Card Apps**, **Q2 Shelf**, **Card Themes**, **Spotify**, **AirPlay sender**, **Games**, **Photos**, **Rockbox**, and **5-star Ratings**. | **Music-only focus.** Removes non-music extras, Card Themes, legacy Modern themes, and 5-star ratings (keeping heart Favourites / **My Fav**) for cleaner menus and extra flash/RAM headroom. |
| **Themes & Visuals** | **Classic**, **Minimal**, **Modern** + installable **Card Themes** (accent picker with Pink, Green, etc.). | **Neo** *(default)*, **Minimal**, and byte-identical **Classic** (built-in only). Neo adds **Multicolor** section accents + 13 tones with live swatches, **Tinted Background**, **Dynamic Cover Colors** on Now Playing, Neo battery capsule, and an updated **At a Glance** lock screen. |
| **Settings** | Split across stock-style Playback, System, and Wireless menus. | **Unified 13-row Settings Hub** (*Music*, *Interface*, *Connections*, *Device*) with native switches, visual pickers, and a 1.5 s linger **Settings Guide** overlay. |
| **Browsing & Sorting** | **Play/Pause hold → Sort** on Albums and Cover Flow; **Disc Headings**, **Split Artists / Split Genres**, and **Repair Playlist**. | Always-visible inline **`Sort By`** row on Albums, Songs, and Playlists (natural A–Z ignoring *The / A / An*), dedicated **Album Detail** header view, and chronological **Artists** 3D Cover Flow. |
| **Input & Controls** | Stock keyboard, stock Now Playing menus, and standard Q2 Pod hold mappings. | Full **4-row touch QWERTY keyboard** (Light / Dark / Tinted), **5 customizable button holds**, single-press **Centre** mode cycling (*Volume → Scrubber → Speed → Large Cover → Live Lyrics*), unified **Now Playing Options** (`⋯` / hold), and always-accessible **Structured Up Next**. |

**In short:** choose **Q2 Pod** if you want the broader platform (Card Apps, Card Themes, Rockbox, Spotify, Split Artists/Genres, or Disc Headings). Choose **Q2 Neo** if you want a distraction-free music player with the **Neo** UI, **Cover Colors**, unified **Settings Hub**, **Album Detail**, **Structured Up Next**, **QWERTY keyboard**, and customizable holds.

<details>
<summary>Customizable button hold defaults (<strong>Settings → Interface → Controls</strong>)</summary>

| Hold | Context | Default | Alternate |
| :--- | :--- | :--- | :--- |
| **Hold Return** | Anywhere | **Home** | `Now Playing` |
| **Hold Play** | Outside Now Playing | **Now Playing** | `Queue Menu` |
| **Hold Centre** | List rows *(Albums, Songs, Artists, Folders, Playlists, Cover Flow)* | **Queue Menu** | `Shut Down` |
| **Hold Centre** | Now Playing | **Options** | `Shut Down` |
| **Hold Play** | Now Playing | **Lock Screen** | `Options` |

</details>

## Install

> [!IMPORTANT]
> Ensure at least 40% battery before flashing, and do not remove the microSD card during the update.

1. Download `update.tar` from [Releases](https://github.com/jackngzx/q2-neo/releases) (or build from stock Shanling Q2 V1.36).
2. Connect your Q2 over USB-C, copy `update.tar` to the root of the microSD card, then safely eject and unplug.
3. Flash on device:
   - **From stock or Q2 Pod:** **System settings → System Update → TF card update**
   - **Already on Q2 Neo:** **Settings → System → System Update → TF card update** (or over Wi-Fi via **Network update**)

## Building

See [docs/building.md](docs/building.md) for prerequisites (`clang`/`lld` with MIPS target, `squashfs-tools`, ImageMagick, Python 3.11+).

```bash
# Build firmware (requires stock Shanling Q2 V1.36 ZIP)
python3 tools/build.py "stock/Q2 Firmware V1.36.zip" --dev --out build/
python3 test/build.py --build build/

# Host lint & unit checks
./tools/format.sh --check && ./tools/tidy.sh
python3 -m mypy tools test/unit && python3 -m pytest test/unit -q
```

## Credits & License

- **Upstream:** [DiamondBond/q2-pod](https://github.com/DiamondBond/q2-pod) — core firmware, toolchain, themes, and test suites.
- **Design inspiration:** [ssarkisy/RockWheel](https://github.com/ssarkisy/RockWheel) — Neo visual language, Cover Colors, inline sorting, and wheel ergonomics.
- **License:** [GPL-3.0-only](LICENSE).
