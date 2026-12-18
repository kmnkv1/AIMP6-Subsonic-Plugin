# AIMP Subsonic Plugin for AIMP 6

[English](README.md) | [Русский](README.ru.md)

**This fork is for AIMP 6 only.** AIMP 5 and older are not supported: the plugin is built against the AIMP 6.00 SDK and refuses to load in an older player. For AIMP 5 use the upstream projects below.

The plugin adds a Navidrome or other Subsonic-compatible server to AIMP's Music Library: browse, search and play the server's music like a local collection.

Version 2.0.2. Built for 64-bit (x64) and 32-bit (x86) AIMP 6; only the x64 build has been tried in a running AIMP (6.00, with Navidrome 0.65).

## Credits

This is a fork, reworked for AIMP 6, of:

- [the-real-ycamblu/AIMP-Subsonic-Plugin](https://github.com/the-real-ycamblu/AIMP-Subsonic-Plugin)
- [my-world-only-me/AIMP-Subsonic-Plugin](https://github.com/my-world-only-me/AIMP-Subsonic-Plugin)

Thanks to their authors and to everyone whose work those projects build on.

## What it does

- A `Subsonic` source in the Music Library with Artists, Albums, Recently added, Genres, Playlists, Favorites and All tracks.
- The whole library is kept in a local index, so opening a section and searching are instant and do not wait for the server.
- The index keeps itself current: it is checked at start and every ten minutes, and reloaded only when the server reports a new scan. `Subsonic → Refresh library` reloads it by hand.
- If the server is slow or unreachable, AIMP stays responsive and the library you already have stays on screen.
- Playback through direct stream URLs: original files or transcoded MP3 / Opus with a bitrate limit. Seeking, tags and covers work as for local files.
- Covers in the player and in the library's thumbnail and group views, cached on disk.
- `Subsonic → Import server playlists` creates AIMP playlists from the server's playlists and updates the ones it created earlier. One way only: nothing is written to the server, and playlists you made yourself are never touched.
- Optional reporting of played tracks to the server (now playing, and a play after half the track or four minutes).
- A settings page in AIMP's options with a non-blocking connection test.
- English, Russian and Chinese interface, following AIMP's language.
- The password is stored encrypted for your Windows account (DPAPI). Login details never appear in the log.

The commands live in one `Subsonic` submenu, both in AIMP's main menu under Utilities and in the Music Library menu.

## Install

1. Download `aimp_subsonic-vX.Y.Z.aimppack` from the [latest release](https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/latest) and open it (double-click, or drop it on AIMP). AIMP installs the plugin into its profile folder without administrator rights and offers to restart. The one package serves 32-bit and 64-bit AIMP.
2. By hand instead: close AIMP, take the zip that matches your AIMP (x64 or x86) and copy `aimp_subsonic.dll` to `AIMP\Plugins\aimp_subsonic\aimp_subsonic.dll`.
3. Start AIMP, open Options → Plugins → Subsonic, enter the server address, username and password, and press `Test connection`.
4. Open the Music Library and choose `Subsonic`. The library loads by itself.

### Updates

Once a day the plugin asks GitHub whether a newer release exists. If one does, `Subsonic → Install update X.Y.Z` appears in the menu and the settings page shows it next to `Install`; `Check now` on that page asks at once. Installing downloads the `.aimppack` from GitHub, checks it against the SHA-256 GitHub publishes for it, and hands it to AIMP, which asks before installing; then restart AIMP. The request carries the plugin's version and nothing else: no server address, no user name, no cookies. `Check for plugin updates once a day` in the settings switches the daily check off.

### Upgrading from 1.x

Replace the DLL. Settings and the saved password are kept. The old cache next to the DLL is copied once to the new data folder, and a grouping saved by 1.x in the Music Library is replaced by the built-in tree.

## Settings

| Setting | Default | Notes |
| --- | --- | --- |
| Server address, username, password | empty | For example `https://music.example.com` or `http://192.168.0.10:4533`. |
| Stream format | MP3 | `Original files` sends the files as they are (needed when the server has no ffmpeg; AIMP plays FLAC, Ogg and Opus itself). A format typed into an earlier version stays available. |
| Max bitrate, kbps | 320 | Used for transcoded formats only. |
| Report played tracks to the server | on | |
| Keep the library up to date automatically | on | |
| Allow self-signed HTTPS certificates | off | Only for your own server on a network you trust. It applies to the plugin's requests; AIMP itself opens the stream URLs. |
| Write a debug log | off | |
| Check for plugin updates once a day | on | See Updates above. |

## Where data is kept

Index, covers, the playlist links and the log (`aimp_subsonic.log`) are in `aimp_subsonic` inside the AIMP profile folder: `%APPDATA%\AIMP\aimp_subsonic` for an installed AIMP, `AIMP\Profile\aimp_subsonic` for a portable one. If that folder cannot be written, `%LOCALAPPDATA%\aimp_subsonic` is used, then the plugin's own folder.

Settings are in AIMP's configuration, section `[AIMPSubsonic]`.

## Not included

- Offline copies of the music.
- Changing anything on the server: playlists, favorites, ratings.
- Podcasts, internet radio, video, jukebox, bookmarks.

## Known limits

- In ordinary playlists AIMP groups stream URLs under "Radio", because its default grouping is by folder. Playlists created by the import command are grouped by album; for others choose a grouping by album in the playlist's menu.
- The Tab key moves through the settings page once a field on it has the focus; AIMP's own dialog does not tab into plugin pages, so click a field first.
- The settings page follows AIMP's interface scale, but not its separate text size option.
- The x86 build passes the same tests as x64 but has not been tried in a running AIMP. There is no arm64ec build.

## Build

CMake, C++23, Visual Studio 2022 or newer. The official AIMP SDK 6.00 is found in `-DAIMP_SDK_DIR=...`, `%AIMP_SDK_DIR%` or `third_party/aimp_sdk`; otherwise CMake downloads it from aimp.ru and checks its SHA-256.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --target aimp_subsonic
```

For 32-bit AIMP configure with `-A Win32`.

Tests (no AIMP and no server needed):

```powershell
cmake --build build --config Release --target aimp_subsonic_tests
ctest --test-dir build -C Release --output-on-failure
```

`-DAIMP_SUBSONIC_SANITIZE=ON` builds the test programs with AddressSanitizer, and `-DAIMP_SUBSONIC_FUZZ=ON` adds `aimp_subsonic_fuzz`, a libFuzzer target for the parsers with seeds in `tests/fuzz-corpus` (both MSVC x64 only; the plugin DLL is never built with a sanitizer).

The version is written once, in `src/Version.h`; `.github/check-version.ps1` checks that `CHANGELOG.md` and a release tag agree with it.
