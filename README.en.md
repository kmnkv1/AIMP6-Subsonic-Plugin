<div align="center">

<img src="docs/images/icon.svg" alt="" width="112">

# AIMP Subsonic

**Your Navidrome or Subsonic library inside AIMP: browse, search and play the server's music as if it were on your disk.**

[![Latest release](https://img.shields.io/github/v/release/kmnkv1/AIMP6-Subsonic-Plugin?style=flat-square&label=release&color=e8862a)](https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/kmnkv1/AIMP6-Subsonic-Plugin/total?style=flat-square&color=e8862a)](https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases)
[![Build](https://img.shields.io/github/actions/workflow/status/kmnkv1/AIMP6-Subsonic-Plugin/build.yml?branch=main&style=flat-square&label=build)](https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/actions/workflows/build.yml)
![AIMP 5.40+](https://img.shields.io/badge/AIMP-5.40%20%7C%206-e8862a?style=flat-square)
![Windows x64 | x86](https://img.shields.io/badge/Windows-x64%20%7C%20x86-0078d4?style=flat-square)

[Русский](README.md) · **English**

[**Download**](https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/latest) · [Install](#install) · [Features](#features) · [Settings](#settings) · [FAQ](#faq) · [Changelog](CHANGELOG.md)

<img src="docs/images/library.png" alt="AIMP with the Subsonic source open: album covers in the Music Library and a server album playing" width="900">

<sub>Screenshot with the public <a href="https://demo.navidrome.org">Navidrome demo</a> library.</sub>

</div>

> [!IMPORTANT]
> **AIMP 5.40 or AIMP 6.** The plugin refuses to load in older versions of AIMP.

## Features

|  |  |
| --- | --- |
| **The whole library, instantly** | Artists, Albums, Recently added, Genres, Playlists, Favorites and All tracks. The library lives in a local index: sections open and search answers without waiting for the server. |
| **Never freezes AIMP** | A slow or unreachable server does not stall the player, and the library you already have stays on screen. |
| **Keeps itself current** | Checked at start and every ten minutes; reloaded only after the server finishes a new scan. |
| **Plays like local files** | Original files (FLAC, Ogg, Opus…) or MP3 / Opus transcoded by the server with a bitrate limit. Seeking, tags, covers and ReplayGain work as usual. |
| **Covers everywhere** | In the player, in the table and in the thumbnail and group views, cached on disk. |
| **Lyrics** | The server's lyrics open in AIMP, line by line in time if the server has them timed. |
| **Ratings** | The server's stars show in the library, and a rating given in AIMP is saved on the server at once. |
| **One queue on all devices** | Started on the phone? Go on in AIMP from the same second. And the other way round. |
| **Server playlists** | One command turns the server's playlists into AIMP playlists and keeps them in sync. |
| **Playlists that last** | A track is kept in a playlist under its own lasting address, `subsonic://…`: change the password, the server's address or the stream format, and everything goes on playing. |
| **Scrobbling** | "Now playing" and play reports, counted after half the track or four minutes. What you heard while the server was out of reach is sent once it is back. |
| **Updates in one click** | The plugin finds a new release on GitHub, checks its SHA-256 and hands it to AIMP. |
| **Private by design** | The password is encrypted for your Windows account (DPAPI); logins reach neither the log nor your playlists. |
| **Speaks your language** | English, Russian and Chinese, following AIMP's language. |

## Install

> [!TIP]
> You need AIMP 6 or AIMP 5.40 (64-bit or 32-bit) and a [Navidrome](https://www.navidrome.org) server or another server with the Subsonic API.

**1. Download** [`aimp_subsonic-vX.Y.Z.aimppack`](https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/latest) from the latest release.

**2. Open it** with a double-click or drop it on AIMP. AIMP installs the plugin into its profile folder by itself, without administrator rights, and offers to restart. The one package serves 32-bit and 64-bit AIMP.

**3. Connect.** Open `Preferences → Plugins → Subsonic`, enter the server address, username and password, and press `Test connection`.

<p align="center"><img src="docs/images/settings.png" alt="The Subsonic page in AIMP's preferences: connection, playback, library and update settings" width="700"></p>

**4. Listen.** Open the Music Library and choose `Subsonic`. The library loads by itself.

<details>
<summary><b>Install by hand instead</b></summary>

1. Close AIMP.
2. Download the zip for your AIMP: `…-x64.zip` for 64-bit, `…-x86.zip` for 32-bit.
3. Copy `aimp_subsonic\aimp_subsonic.dll` from the zip to `AIMP\Plugins\aimp_subsonic\aimp_subsonic.dll`.
4. Start AIMP and continue from step 3 above.

</details>

<details>
<summary><b>Upgrading from 1.x</b></summary>

Install 2.x over it. Settings and the saved password are kept. The old cache next to the DLL is copied once to the new data folder, and in AIMP 6 a grouping saved by 1.x in the Music Library is replaced by the built-in tree (in AIMP 5.40 it stays in the grouping list and can be deleted there). If 1.x was in `AIMP\Plugins` and the new version went to the profile folder, AIMP loads the profile copy; the old folder can be deleted.

</details>

## Updates

Once a day the plugin asks GitHub whether a newer release exists. When there is one, `Install update X.Y.Z` appears in the `Subsonic` menu and next to `Install` on the settings page; `Check now` asks at once.

<p align="center"><img src="docs/images/menu.png" alt="AIMP's main menu, Utilities → Subsonic: Refresh library, Import server playlists, Continue from another device, Hand the queue over to the server, Settings, Install update" width="600"></p>

Installing downloads the `.aimppack` from this repository's releases only, opens it only if its SHA-256 matches the one GitHub publishes, and hands it to AIMP, which installs it and offers to restart. The request carries the plugin's version and nothing else: no server address, no user name, no cookies. `Check for plugin updates once a day` switches the daily check off.

## Usage

All commands live in one `Subsonic` submenu, in AIMP's main menu under `Utilities` and in the Music Library menu:

| Command | What it does |
| --- | --- |
| `Refresh library` | Reloads the index from the server now. |
| `Import server playlists` | Creates AIMP playlists from the server's playlists and updates the ones it created before. Your own playlists are never touched. |
| `Continue from another device` | Takes the queue another player saved on the server and goes on from the same place. |
| `Hand the queue over to the server` | Saves the queue from the playing track on (about 250 tracks) on the server, to go on with another device. |
| `Settings` | Opens the plugin's settings page. |
| `Install update X.Y.Z` | Shown when a newer release is out. |

## Settings

| Setting | Default | Notes |
| --- | --- | --- |
| Server address, username, password | empty | For example `https://music.example.com` or `http://192.168.0.10:4533`. |
| Stream format | MP3 | `Original files` sends the files as they are: needed when the server has no ffmpeg; AIMP plays FLAC, Ogg and Opus itself. A format typed into an earlier version stays available. |
| Max bitrate, kbps | 320 | Used for transcoded formats only. |
| Report played tracks to the server | on | |
| Keep the library up to date automatically | on | |
| Allow self-signed HTTPS certificates | off | Only for your own server on a network you trust. It applies to the plugin's requests; AIMP itself opens the stream URLs. |
| Write a debug log | off | |
| Check for plugin updates once a day | on | See [Updates](#updates). |

Settings are kept in AIMP's configuration, section `[AIMPSubsonic]`.

## FAQ

<details>
<summary><b>The library is empty</b></summary>

Press `Test connection` on the settings page: it says in words what went wrong (address, login, certificate, network). If the connection is fine, run `Subsonic → Refresh library`. Still empty? Turn on `Write a debug log`, repeat, and look at `aimp_subsonic.log` (see [Where data is kept](#where-data-is-kept)).
</details>

<details>
<summary><b>Tracks don't play, or stop right away</b></summary>

If the server has no ffmpeg it cannot transcode: choose `Original files` as the stream format.
</details>

<details>
<summary><b>Tab does not move into the settings page</b></summary>

AIMP's dialog does not tab into plugin pages. Click a field first; then Tab moves through the page.
</details>

## Where data is kept

The index, covers, playlist links and the log (`aimp_subsonic.log`) are in `aimp_subsonic` inside the AIMP profile folder: `%APPDATA%\AIMP\aimp_subsonic` for an installed AIMP, `AIMP\Profile\aimp_subsonic` for a portable one. If that folder cannot be written, `%LOCALAPPDATA%\aimp_subsonic` is used, then the plugin's own folder.

## Not included

- Offline copies of the music.
- Changing playlists and favorites on the server.
- Podcasts, internet radio, video, jukebox, bookmarks.

## Known limits

- A `subsonic://…` address belongs to the server the settings name now. After a move to a server with another library, import the playlists again.
- The settings page follows AIMP's interface scale, but not its separate text size option.
- Tested with AIMP 6.00 x64, AIMP 5.40 x64 and x86, and Navidrome 0.65. There is no ARM (arm64ec) build.

## Build from source

<details>
<summary><b>CMake, C++23, Visual Studio 2022 or newer</b></summary>

The official AIMP SDK 6.00 is found in `-DAIMP_SDK_DIR=...`, `%AIMP_SDK_DIR%` or `third_party/aimp_sdk`; otherwise CMake downloads it from aimp.ru and checks its SHA-256.

```powershell
cmake -S . -B build -A x64          # -A Win32 for 32-bit AIMP
cmake --build build --config Release --target aimp_subsonic
```

Tests need neither AIMP nor a server:

```powershell
cmake --build build --config Release --target aimp_subsonic_tests
ctest --test-dir build -C Release --output-on-failure
```

`-DAIMP_SUBSONIC_SANITIZE=ON` builds the test programs with AddressSanitizer, and `-DAIMP_SUBSONIC_FUZZ=ON` adds `aimp_subsonic_fuzz`, a libFuzzer target for the parsers with seeds in `tests/fuzz-corpus` (both MSVC x64 only; the plugin DLL is never built with a sanitizer).

The version is written once, in `src/Version.h`; `.github/check-version.ps1` checks that `CHANGELOG.md` and a release tag agree with it. Every push is built for x64 and x86 and tested, also under AddressSanitizer and with a fuzzing run; a `v*` tag publishes the zips and the `.aimppack` as a draft release.

</details>

## Credits

A fork of these projects, reworked for AIMP 6 and 5.40:

- [the-real-ycamblu/AIMP-Subsonic-Plugin](https://github.com/the-real-ycamblu/AIMP-Subsonic-Plugin)
- [my-world-only-me/AIMP-Subsonic-Plugin](https://github.com/my-world-only-me/AIMP-Subsonic-Plugin)

Thanks to their authors and to everyone whose work those projects build on. Screenshots use the music of the public [Navidrome demo](https://demo.navidrome.org).
