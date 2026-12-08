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
> **Q2 Neo** is an independent, music-focused fork of [DiamondBond/q2-pod](https://github.com/DiamondBond/q2-pod) (GPLv3), built on Shanling Q2 stock firmware V1.39. All core firmware plumbing and audio/codec patches originate from Q2 Pod. Q2 Neo's interface and UI are heavily inspired by [ssarkisy/RockWheel](https://github.com/ssarkisy/RockWheel). Please report Q2 Neo issues here rather than upstream.

> [!IMPORTANT]
> **Purely for music — not a feature-parity fork:** Feature additions and requests must be deliberate and adhere to Q2 Neo's music-only focus. Do not expect feature parity with upstream [Q2 Pod](https://github.com/DiamondBond/q2-pod).

## Highlights

### Neo Interface & Adaptive Cover Colors

Flat, high-contrast **Neo** interface baked directly into the firmware. Configure **Light / Dark / Auto**, **Rounded Corners**, **Multicolor** section accents + 13 single tones with live preview, and **Tinted** or **Clean** backgrounds under **Appearance → Look & Feel**, paired with **Dynamic Cover Colors** on Now Playing, the redesigned Neo battery pill, and a dedicated **At a Glance** lock screen (*Cover Colour / Plain / Blurred Cover* backgrounds, 6 built-in wallpapers, *Classic Slider*, and *Return / Wheel Unlocks*).

| Neo Interface | Colour Picker | Adaptive Now Playing Background |
| :---: | :---: | :---: |
| ![](assets/screenshots/neo-home-modes.gif) | ![](assets/screenshots/neo-colour-picker.gif) | ![](assets/screenshots/neo-cover-colors.gif) |

### Unified Settings Hub & Linger Guide

One flat 13-row **Settings** hub (*Music*, *Interface*, *Connections*, *Device*) with native toggle switches, checkmark pickers, revamped **Power** idle controls (*Idle Mode*, *Shutdown Timer*, *Standby Shutdown*), and a non-shrinking **Settings Guide** overlay that appears after lingering 1.5 s on any option.

| Settings Hub | Native Toggles & Settings Guide |
| :---: | :---: |
| ![](assets/screenshots/neo-settings-hub.png) | ![](assets/screenshots/neo-settings-guide.png) |

### Library & Sort-Aware Browsing

Inline **`Sort By`** row on Albums, Songs, and Playlists (natural A–Z ignoring *The / A / An*), sort-aware fast-scroll indicators (**Artist**, **Album**, or release decade like `90s` / `2000s`), dedicated **Album Detail** view with cover header and numbered tracks, and chronological **Artists** 3D Cover Flow.

| Albums | Album Detail |
| :---: | :---: |
| ![](assets/screenshots/neo-albums-light.png) | ![](assets/screenshots/neo-album-detail.png) |

### Now Playing, Queue & Wheel Controls

Single-press **Centre** cycling (*Volume → Scrubber → Speed → Large Cover → Live Lyrics*), unified full-screen **Now Playing Options** (`⋯` or hold), always-accessible **Structured Up Next**, and **5 customizable button holds**.

| Now Playing Options | Structured Up Next |
| :---: | :---: |
| ![](assets/screenshots/neo-np-options.png) | ![](assets/screenshots/neo-up-next.png) |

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

### Rotary Search, Romaji/Hangul Matching & Wheel-Enabled QWERTY

Live **Rotary Search** (default for Library Search, configurable under **Settings → Interface → Controls**) pairs a circular wheel ribbon (`A–Z`, `0–9`, `↓`, `␣`, `⌫`) with instant grouped **Artists**, **Albums**, and **Songs** results (`<<` for quick backspace, `>>` to browse results, and one-tap switching to QWERTY). Built-in **Japanese & Korean romanization search** lets ASCII queries match Hiragana, Katakana, a bundled 4,003-character Kanji reading table, and Korean Hangul across both Rotary Search and QWERTY (live top-match strip and full **Songs / Artists / Albums** tabs). The **4-Row QWERTY Keyboard** (`lower`, `upper`, `123`, `sym`, plus Pinyin) supports both touch and continuous scroll-wheel typing across all text inputs (Search, Wi-Fi passwords, TIDAL login, Scrobbling, and playlists).

| Rotary Search (Romaji & CJK) | QWERTY (Wheel & Live Match) |
| :---: | :---: |
| ![](assets/screenshots/neo-rotary-search.png) | ![](assets/screenshots/neo-keyboard-dark.png) |

### 15 Built-In Languages

Select your interface language directly under **Settings → System → Language** — all 15 languages are baked straight into the firmware with zero SD-card language packs required, including localized **Settings Guide** descriptions, locale-aware lock screen dates, and Simplified Pinyin T9 input + pinyin sorting for Chinese:

**English** · **Deutsch** · **Español** · **Français** · **Italiano** · **日本語** · **한국어** · **Polski** · **Português** · **Русский** · **ไทย** · **Türkçe** · **Tiếng Việt** · **简体中文** · **繁體中文**

### Fast Incremental Scan & Audiophile Core

**Quick Library Scan** diffs your card against a compact file-signature manifest to skip unchanged files and preserve **Recently Added** order (**Automatic Update** runs silently on USB disconnect or SD insertion). Retains gapless FLAC/MP3/AAC/Opus/Ogg & USB DAC, Crossfade, 30-band Parametric EQ + AutoEQ, ReplayGain, DSD & DAC filters, built-in **TIDAL**, **Internet Radio**, **Podcasts**, **`.m4b` Audiobooks**, lyrics/cover matching, Last.fm/ListenBrainz scrobbling, Wi-Fi File Transfer, Custom Boot Logos, and OTA **Network Update**.

| Format & Bitrate Badge | Albums |
| :---: | :---: |
| ![](assets/screenshots/neo-np-light.png) | ![](assets/screenshots/neo-albums-dark.png) |

## Install

> [!IMPORTANT]
> Ensure at least 40% battery before flashing, and do not remove the microSD card during the update.

1. Download `update.tar` from [Releases](https://github.com/jackngzx/q2-neo/releases) (or build from stock Shanling Q2 V1.39).
2. Connect your Q2 over USB-C, copy `update.tar` to the root of the microSD card, then safely eject and unplug.
3. Flash on device:
   - **From stock or Q2 Pod:** **System settings → System Update → TF card update**
   - **Already on Q2 Neo:** **Settings → System → System Update → TF card update** (or over Wi-Fi via **Network update**)

## Building

See [docs/building.md](docs/building.md) for prerequisites (`clang`/`lld` with MIPS target, `squashfs-tools`, ImageMagick, Python 3.11+).

```bash
# Build firmware (requires stock Shanling Q2 V1.39 ZIP)
python3 tools/build.py "stock/Q2 Firmware V1.39.zip" --dev --out build/
python3 test/build.py --build build/

# Host lint & unit checks
./tools/format.sh --check && ./tools/tidy.sh
python3 -m mypy tools test/unit && python3 -m pytest test/unit -q
```

## Credits & License

- **Upstream:** [DiamondBond/q2-pod](https://github.com/DiamondBond/q2-pod) — core firmware, toolchain, audio/codec patches, and test suites.
- **Design inspiration:** [ssarkisy/RockWheel](https://github.com/ssarkisy/RockWheel) — Neo visual language, Cover Colors, inline sorting, and wheel ergonomics.
- **License:** [GPL-3.0-only](LICENSE).
