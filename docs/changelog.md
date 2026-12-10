# Changelog

- **1.3.2**:
  - **Album Cover Art & SD Storage Refresh Fix:** refreshes stock SD card storage state (`get_tfcard_memory`) once per mount in `ringnav_cardmount` whenever the card mounts after boot, is hot-swapped, or returns from USB Storage, fixing missing **Library → Albums** cover art (and `0.00 GB` storage reporting in **About**) caused by stock skipping every cover task while `g_sd_remain` stayed `0`.

- **1.3.1**:
  - **Now Playing Options Headers Fix:** restores the **PLAYBACK** and **SETTINGS** section header bands on the **Now Playing Options** page (`np_options_page`) by letting each row and header keep its explicit height instead of forcing `item_height` across the list.
  - **RTC Clock Persistence Fix:** patches V1.39's boot-time RTC sync (`hwclock -s` → `hwclock -su`) to match Q2 Neo's UTC RTC writes (`hwclock -wu`), so the clock keeps accurate local time across shutdown and cold boot without Wi-Fi.

- **1.3.0**:
  - **Shanling Q2 V1.39 Base:** rebases Q2 Neo onto official stock firmware V1.39 and links V1.39's **Certification** page from **Settings → System → About**.
  - **Bluetooth & Headset Volume Redesign:** reorganizes **Bluetooth** into **Connection**, **Paired Devices**, **Available Devices**, and **Audio & Controls** with clean two-line rows, and redesigns **Headset Volume** into a live `0–100%` slider with scroll-wheel, touch drag, `−` / `Max` / `+` controls, and a disconnected state.
  - **QWERTY Search Ergonomics:** automatically opens the **QWERTY** keyboard when entering **Search**, maps `<<` to Backspace and `>>` to Done/Results while typing, removes the redundant `<` chevron, widens the search bar, and enlarges the Rotary/QWERTY toggle clear of the curved glass edge.
  - **Home Split View Storage Ring:** replaces the Settings cog in **Home** Split View with a live SD card storage donut ring showing `% USED`, free capacity, and used/total gigabytes (with low-space warning tints and cog fallback when unmounted).
  - **Maintenance & Localization:** removes leftover code, unused assets, and obsolete strings from retired features, and updates all 15 built-in languages and **Settings Guide** entries for the new UI.

- **1.2.0**:
  - **15 Built-In Languages:** removes external SD-card / card-app language loading and bakes 14 complete translations directly into `/release/lang/` alongside English (`Deutsch`, `Español`, `Français`, `Italiano`, `日本語`, `한국어`, `Polski`, `Português`, `Русский`, `ไทย`, `Türkçe`, `Tiếng Việt`, `简体中文`, `繁體中文`), always available under **Settings → System → Language** with build-time validation and zero flash copies to `/mnt/data`.
  - **Localized Settings Guide:** exports all **Settings Guide** descriptions for translation and matches rows by canonical `tr_text` key as well as active translations so linger descriptions work in every language.
  - **Japanese & Korean Romaji / Hangul Search:** adds on-device ASCII romaji and Korean Revised Romanization matching across **Rotary Search**, the **QWERTY** live top-match strip, and **QWERTY** full search tabs (**Songs**, **Artists**, **Albums**), combining deterministic Hiragana/Katakana and Hangul decomposition with a compact built-in 4,003-character Kanji reading table (`/release/lang/kanji.bin`).
  - **Rotary Search Songs Fix:** fixes Rotary Search and the QWERTY preview strip to query `songtable`'s `name` column so song title matches work reliably alongside filename matches.

- **1.1.0**:
  - **Rotary Search:** adds a wheel-first Library search (default, configurable under **Settings → Interface → Controls**) pairing a circular character ribbon (`A–Z`, `0–9`, `↓`, `␣`, `⌫`) with instant grouped **Artists**, **Albums**, and **Songs** results, quick `<<` backspace / `>>` browse actions, and one-tap switching to QWERTY.
  - **Wheel-Navigable QWERTY Keyboard:** brings continuous scroll-wheel typing to the 4-row QWERTY keyboard (`lower`, `upper`, `123`, `sym`, and Pinyin) across Search, Wi-Fi passwords, TIDAL login, Scrobbling, and playlists, with a live 1-line top-match preview strip above the keys.
  - **Pure Neo Firmware:** removes the legacy Classic and Minimal themes and the XML theme engine, baking Neo directly into the firmware (`-48 KB` payload, `-213 KB` rootfs), renames **Settings → Appearance → Theme & Look** to **Look & Feel**, and removes the **Theme** picker.
  - **At a Glance Lock Screen:** makes **At a Glance** the sole lock screen layout (removing legacy Default/Standard/Large layouts along with **Layout** and **Clock** settings) while keeping the 6 built-in wallpapers, **Background** (*Cover Colour / Plain / Blurred Cover*), **Classic Slider**, **Return Unlocks**, and **Wheel Unlocks**.

- **1.0.3**:
  - **Smoother UI & Cover Flow:** faster scrolling and snappier responsiveness across menus, lists, and Cover Flow.
  - **Sort-Aware Fast-Scroll Indicators:** shows the active sort key (**Artist**, **Album**, or release decade like `90s` / `2000s`) when fast-scrolling **Songs** and **Albums**, and hides the letter popup on **Playlists** sorted by **Modified**.
  - **Cleaner Library Menu:** removes **Era**, **Long Songs**, and **Hi-Res** (along with **Hide Hi-Res**) and renames **My Fav** to **Favourites**.
  - **Revamped Power Controls:** adds **10 min**, **30 min**, **1 hour**, and **2 hour** Auto-Shutdown timers, and simplifies **Settings → Power** into **Idle Mode**, **Shutdown Timer**, and **Standby Shutdown** (automatically hiding inactive options).

- **1.0.2**:
  - **Quick Library Scan & SD Card Safety:** protects the library database and manifest on mid-scan SD card pulls, memory pressure, or `SQLITE_BUSY`; fixes tag refresh for `.dff`/`.tak`/`.dts`/`.ac3`; and makes manifest, cover, and lyrics writes atomic and `fsync`-backed.
  - **Neo Up Next:** fixes row indexing across **Next in Queue** and **Next From List** headers so holding **Play/Pause** moves the exact selected track.
  - **Now Playing Controls & Options:** keeps Centre-button modes in sync after Scrub timeout or Large Cover exit, prevents stray off-screen popups, and fixes reopening **Now Playing Options** (`⋯` / hold) after jumping to an artist or album.
  - **Memory & UI Stability:** frees cover bitmaps when closing **Album Detail** and **Artists** pages and cleans up **Settings Guide** overlays and row caches on exit.
  - **USB Storage & Network Workers:** cleanly stops active **Network Update**, **Scrobble**, and **TIDAL** workers (including active `ffmpeg` tagging) before entering **USB Storage**; upgrades OTA version checks to numeric semver (`1.10.0 > 1.2.0`) with transient `5xx`/`429` retries; and fixes Scrobble read-error reporting, TIDAL cache trimming on OOM, and playback/settings thread safety.

- **1.0.1**:
  - **Now Playing Large Cover:** fixed Centre-button cycling into Large Cover (`bigcover_page`) and prevented wheel turns from closing Large Cover while active.
  - **Playback Speed Nudge:** pressing Centre into Speed mode on music tracks now shows an inline `"Playback Speed: Podcasts & Audiobooks only"` pill instead of silently skipping the mode.

- **1.0.0**:
  - Initial public release of **Q2 Neo**, an independent, music-focused custom firmware for the Shanling Q2 built on stock firmware V1.36 and forked from [DiamondBond/q2-pod](https://github.com/DiamondBond/q2-pod).
  - **Neo Theme:** flat, high-contrast default UI inspired by Rockwheel with Light, Dark, and Auto (sunrise/sunset) modes, **Multicolor** plus 13 accent tones with live swatch previews, **Tinted Background**, **Cover Colors** (Accent Only, Full Tint, Vibrant), **Classic Bold** UI + `17 px` Inter Medium metadata typography, rounded section headers, a redesigned Neo battery capsule (**Percent Inside** and **Icon**), and a redesigned **At a Glance** lock screen with a live battery-percentage pill. Classic and Minimal themes remain included and preserved.
  - **Unified Settings Hub:** redesigned **Home → Settings** into a flat 13-row hub grouped into **Music**, **Interface**, **Connections**, and **Device**, with native toggle switches, right-aligned value rows, live-preview visual pickers, and a non-intrusive **Settings Guide** overlay that appears after lingering on an option.
  - **Fast Incremental Library Scanner:** added a manifest-backed incremental diff scanner (`Quick Library Scan`) that skips unchanged files, removes deleted tracks via indexed lookups, refreshes modified tags in place, supports zero-prompt **Automatic Update** on USB disconnect or SD card insertion, and includes a clean **Full Library Scan** option.
  - **Library & Cover Flow Ergonomics:** added Neo's **Album Detail** screen with reliable cover resolution, inline **Sort By** headers, chronological **Artists** 3D Cover Flow, and twin-album cover art disambiguation.
  - **Now Playing, Queue & Controls:** introduced a unified full-screen **Now Playing Options** menu (`⋯` or hold), structured **Up Next** queue with context actions, five customizable button holds (list **Hold Centre / Return / Play** and Now Playing **Hold Centre / Play**), and a fix for stale AWTK long-press slots after cancelling **Shut Down?**.
  - **On-Screen QWERTY Keyboard:** added a full 4-row touch QWERTY keyboard with Shift/Symbols/Accents/Backspace/Space/Done keys for Wi-Fi passwords, TIDAL login, Last.fm/ListenBrainz setup, and playlist naming.
  - **Audio, Streaming & Performance:** retains gapless playback (FLAC, MP3, AAC, Opus, Vorbis, ALAC), ReplayGain, 10-band Parametric EQ + AutoEQ, Crossfade, built-in TIDAL & Internet Radio, lyrics/cover matching, and Last.fm/ListenBrainz scrobbling; trims non-music extras (Card Apps, Q2 Shelf, Card Themes, 5-star Ratings, Spotify, AirPlay sender, Games, Photos, Rockbox) and optimizes rendering, memory, and flash I/O.
