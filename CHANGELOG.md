# Changelog

Every release of the plugin, newest first. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/).

## [2.0.4] - 2026-12-21

Quick search in AIMP 5.40, and OR filters from other plugins.

### Fixed

- **Quick search in AIMP 5.40** (the search box under the Music Library table) now filters Subsonic tracks; before, it showed the whole library whatever you typed. AIMP 5.40 hands the search text over differently from AIMP 6.
- **Filters joined by OR** are honoured: a request such as "Title contains X or Artist contains X" (from other plugins, for example AIMP MCP) used to be treated as AND and found nothing.

### Changed

- The plugin's description on AIMP's Plugins page is in English, like AIMP's own plugins: AIMP asks for it before it knows the interface language.

## [2.0.3] - 2026-12-21

AIMP 5.40 support.

### Added

- **AIMP 5.40 is supported again**, next to AIMP 6. Library, playback, covers, settings and updates work the same in both.

## [2.0.2] - 2026-12-18

One-click install, updates from inside the plugin, faster start-up.

### Added

- **One-click install.** Open `aimp_subsonic-vX.Y.Z.aimppack` (double-click, or drop it on AIMP) and AIMP installs the plugin itself, without administrator rights, for 32-bit and 64-bit alike. The zips remain for installing by hand.
- **Updates.** Once a day the plugin looks for a newer release on GitHub and offers it in the `Subsonic` menu and on the settings page (`Check now`, `Install`). The package is downloaded from this repository's releases only and opened only if its SHA-256 matches the one GitHub publishes; AIMP then installs it and offers to restart. Nothing about you or your server is sent. The check can be switched off.

### Changed

- **Start-up with a large library is several times faster:** a saved index of 20 000 tracks loads in about 0.13 s instead of about 1 s.
- A good deal less code inside (16 source files instead of 36); built as C++23.

### Fixed

- The values in a column filter's list no longer change places when they differ only in upper and lower case.
- If the password cannot be encrypted, saving the settings now changes nothing instead of saving half of them.

## [2.0.1] - 2026-12-18

Robustness only; nothing looks or works differently.

### Fixed

- **An internal error in the plugin can no longer close AIMP.** It is stopped where AIMP or Windows calls the plugin, written to `aimp_subsonic.log` (also when the debug log is off), and the plugin carries on: a failed refresh ends instead of staying "loading", and the connection test button comes back.
- A damaged answer from the server, or a damaged cache file, could make the library refresh hang forever and keep AIMP from closing. Found by fuzzing the parsers.

### Changed

- The tests also run under AddressSanitizer, and the parsers are fuzzed on every build.

## [2.0.0] - 2026-12-17

The plugin reworked for AIMP 6. **AIMP 5 and older are not supported any more;** the plugin refuses to load there. Built for x64 and x86; there is no arm64ec build.

### Fixed

- **The Music Library was empty in AIMP 6:** every request for rows or tree nodes crashed inside the plugin while reading AIMP's filter values. The plugin is now built against the AIMP 6.00 SDK.
- A grouping saved by 1.x in the Music Library hid the new tree; it is replaced by the built-in one.
- Importing server playlists could empty a playlist of your own that had the same name as one on the server. Playlists that contain anything but this server's tracks are never touched.
- A response cut off halfway could replace the library with a partial one. A failed or incomplete refresh now leaves the library as it was and says why.
- A play was reported to the server when a track was stopped or skipped early. It is reported after half the track or four minutes.
- Thumbnail and group views of the library showed no covers.

### Added

- New sections: Recently added and Genres.
- One `Subsonic` submenu with Refresh library, Import server playlists and Settings.
- New settings: report played tracks to the server, keep the library up to date automatically.
- Russian interface next to English and Chinese; connection errors are explained in words.
- The DLL carries its version; the version is written in one place.

### Changed

- **The library is held in a local index:** sections and search are instant, and AIMP stays responsive when the server is slow or unreachable. Start-up with the plugin is about as fast as without it.
- The index keeps itself current (at start and every ten minutes, reloading only after a new server scan) without a message box. `Refresh library` remains for a reload by hand.
- Cache, covers and log moved to the AIMP profile folder (`aimp_subsonic`), with fallbacks when it is not writable. The old cache is copied once.
- The settings page looks like AIMP's own pages, fits at every interface scale, has a drop-down for the stream format and a connection test that does not block the dialog.
- Imported server playlists are grouped by album.

### Removed

- Support for AIMP 5.
- `Copy Stream URLs` in the context menu: the URLs contain login tokens.
- Custom groupings of the Subsonic source: it has one built-in tree.
- The `Library page size` setting on the settings page; a saved value is still used.
- The `subsonic.local.json` fallback, which kept the password in a plain-text file.
- Re-import of all server playlists at every start, and the rewriting of tags in existing playlists; imported playlists are updated by the refresh instead.
- The Chinese README and the screenshots of the old interface.

## 1.1 - upstream forks, after 1.0.0

Changes made in the upstream forks before this one; AIMP 5.

### Added

- `Subsonic -> Import Server Playlists`: server playlists are created as real AIMP playlists in the Playlist Manager, filled with direct stream URLs and full metadata. Re-running the command updates previously imported playlists (rename included) using a persistent server-to-AIMP playlist link stored next to the metadata cache; already-imported playlists are also refreshed silently on AIMP startup. Playlists you closed in AIMP are not recreated automatically; run the import command to bring them back. The import is one-way (server to AIMP).
- `raw` stream format: requests the original file without transcoding and omits `maxBitRate`, which makes playback work on Navidrome servers without ffmpeg.
- Dry parser tests with Navidrome-shaped responses (`aimp_subsonic_json_tests`).

### Changed

- No 500-row cap in the Music Library views: Tracks, Favorites, Albums, and playlist/album/artist track lists show the whole library. The library page size setting only controls how many items are requested from the server per API call (`search3`/`getAlbumList2` allow at most 500); listings paginate until the server runs out of results.

### Fixed

- `getArtists` parsing collects artists from every index group; Navidrome groups artists by letter, and only the first group was read before.
- Parsing of OpenSubsonic responses (Navidrome 0.51+) that nest arrays and objects inside song/album/playlist entries (`genres`, `artists`, `replayGain`, `releaseDate`, `contributors`, ...): `getSong` returned no track and `getPlaylists`/`getPlaylist` mixed entry objects into playlist objects.
- JSON object fields are read only from the top level of each entry, so nested OpenSubsonic values (for example `releaseDate.year`) can no longer leak into track/album fields.

## 1.0.0 - upstream, initial public release

### Added

- A Subsonic/Navidrome music library storage for AIMP with Artists, Albums, Favorites, Tracks, and Playlists sections.
- DirectURL playback through Subsonic `/rest/stream.view` with configurable stream format and maximum bitrate.
- A persistent metadata index for tracks, artists, albums, playlists, starred tracks, and ordered album/playlist snapshots.
- A background `Build / Refresh Metadata Index` command using AIMP's thread service.
- A file-info provider and playlist metadata repair so direct stream URLs can recover title, artist, album, duration, rating, and Subsonic identity from the metadata cache.
- Cover art loading and local artwork cache via Subsonic `getCoverArt`.
- Subsonic now-playing and played scrobble events.
- Quick search for central Music Library table rows, with `search3` fallback for global track searches.
- AIMP Options settings for server URL, username, password, stream format, bitrate, library page size, debug logging, and self-signed TLS mode.
- Windows DPAPI-protected password storage for AIMP settings, with `subsonic.local.json` kept only as an optional development fallback.
- Diagnostic redaction for Subsonic auth query values and common secret fields before writing logs.

[2.0.4]: https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/compare/v2.0.3...v2.0.4
[2.0.3]: https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/compare/v2.0.2...v2.0.3
[2.0.2]: https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/compare/v2.0.1...v2.0.2
[2.0.1]: https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/compare/v2.0.0...v2.0.1
[2.0.0]: https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/tag/v2.0.0
