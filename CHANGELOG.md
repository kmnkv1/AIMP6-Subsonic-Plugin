# Список изменений · Changelog

Каждая версия описана сначала по-русски, затем по-английски (each version: Russian first, then English).
Формат: [Keep a Changelog](https://keepachangelog.com/ru/1.1.0/), версии: [Semantic Versioning](https://semver.org/lang/ru/).

## [2.1.0] - 2026-12-22

Тексты песен, оценки, общая очередь с телефоном и плейлисты, которые переживают смену пароля и сервера.

### Добавлено

- **Тексты песен** с сервера открываются в AIMP, построчно по времени, если сервер хранит их с метками.
- **Оценки из AIMP** сохраняются на сервере: поставьте звёзды одному треку или сразу всему альбому.
- **Общая очередь:** «Продолжить с другого устройства» берёт очередь с сервера и продолжает с той же секунды, «Передать очередь на сервер» отдаёт её телефону или другому плееру.
- **Постоянные адреса треков** `subsonic://…`: плейлисты продолжают играть после смены пароля, адреса сервера или формата потока. Плейлисты прошлых версий играют тоже, а импортированные с сервера сами переходят на новые адреса.
- **Прослушивания без связи** записываются и отправляются, когда сервер снова доступен, со временем, когда вы слушали, – даже если AIMP успели закрыть.
- **Колонки «Количество воспроизведений» и «Последнее воспроизведение»** в фонотеке; раз в сутки они и оценки обновляются с сервера.
- **ReplayGain** с сервера: громкость альбомов и треков выравнивается средствами AIMP.
- Серверные плейлисты с одинаковыми именами получают каждый свой плейлист в AIMP.

### Изменено

- Обложки с сервера показываются в плеере при любых настройках поиска обложек в AIMP и загружаются быстрее: в размере, который нужен экрану.
- Ответы сервера передаются сжатыми: медиатека загружается быстрее.
- В плейлистах хранятся только адреса треков, без данных для входа.
- Документация начинается с русского языка. Плагин проверен и в 32-битном AIMP 5.40.

### English

Lyrics, ratings, one queue with your phone, and playlists that outlive a new password or server address.

- Added **lyrics** from the server, line by line in time if the server has them timed.
- Added **ratings from AIMP**, saved on the server: rate one track or a whole album at once.
- Added a **shared queue:** `Continue from another device` takes the server's queue and goes on from the same second, `Hand the queue over to the server` gives it to your phone or another player.
- Added **lasting track addresses**, `subsonic://…`: playlists go on playing after a new password, server address or stream format. Playlists of earlier versions play too, and those imported from the server move to the new addresses by themselves.
- Added **plays without a connection:** they are written down and sent once the server is back, with the time you listened, even if AIMP was closed meanwhile.
- Added the **Playback count and Last playback columns** to the Music Library; they and the ratings are brought up to date once a day.
- Added **ReplayGain** from the server: AIMP evens out the volume of albums and tracks.
- Server playlists that share a name each get an AIMP playlist of their own.
- The server's covers show in the player whatever AIMP's cover search settings are, and load faster, in the size a screen needs.
- The server's answers travel compressed: the library loads faster.
- Playlists hold track addresses only, no login data.
- The documentation starts in Russian. The plugin is also tested in 32-bit AIMP 5.40.

## [2.0.4] - 2026-12-21

- **Быстрый поиск в AIMP 5.40** (поле под таблицей фонотеки) фильтрует треки Subsonic.
- **Условия «или»** в запросах других плагинов, например AIMP MCP: «название содержит X или исполнитель содержит X».
- Описание плагина на странице «Плагины» – на английском, как у собственных плагинов AIMP.

### English

- **Quick search in AIMP 5.40** (the box under the Music Library table) filters Subsonic tracks.
- **OR conditions** in requests of other plugins, for example AIMP MCP: "Title contains X or Artist contains X".
- The plugin's description on AIMP's Plugins page is in English, like AIMP's own plugins.

## [2.0.3] - 2026-12-21

- **Поддержка AIMP 5.40** рядом с AIMP 6: медиатека, воспроизведение, обложки, настройки и обновления работают одинаково.

### English

- **AIMP 5.40 is supported** next to AIMP 6: library, playback, covers, settings and updates work the same in both.

## [2.0.2] - 2026-12-18

- **Установка в один клик:** откройте `aimp_subsonic-vX.Y.Z.aimppack`, и AIMP сам установит плагин, без прав администратора, для 32 и 64 бит. Zip-архивы остаются для ручной установки.
- **Обновления:** раз в сутки плагин ищет новый релиз на GitHub и предлагает его в меню `Subsonic` и в настройках. Пакет берётся только из релизов этого репозитория и открывается, только если его SHA-256 совпадает с опубликованным GitHub. О вас и вашем сервере ничего не передаётся; проверку можно отключить.
- **Запуск с большой медиатекой в несколько раз быстрее:** индекс из 20 000 треков загружается примерно за 0,13 с.
- Настройки сохраняются целиком или остаются прежними, а порядок значений в фильтрах колонок постоянный.
- Код компактнее (16 файлов вместо 36), сборка в C++23.

### English

- **One-click install:** open `aimp_subsonic-vX.Y.Z.aimppack` and AIMP installs the plugin itself, without administrator rights, for 32-bit and 64-bit alike. The zips remain for installing by hand.
- **Updates:** once a day the plugin looks for a new release on GitHub and offers it in the `Subsonic` menu and in the settings. The package comes from this repository's releases only and is opened only if its SHA-256 matches the one GitHub publishes. Nothing about you or your server is sent; the check can be switched off.
- **Start-up with a large library is several times faster:** an index of 20 000 tracks loads in about 0.13 s.
- Settings are saved as a whole or stay as they were, and the values in column filters keep their order.
- Less code inside (16 files instead of 36), built as C++23.

## [2.0.1] - 2026-12-18

- **Дополнительная защита AIMP:** любая внутренняя ошибка плагина остаётся внутри него, записывается в `aimp_subsonic.log`, и плагин продолжает работу.
- Повреждённые ответы сервера и файлы кэша распознаются и пропускаются.
- Тесты идут и под AddressSanitizer, а парсеры проверяются фаззингом при каждой сборке.

### English

- **Extra protection for AIMP:** any internal error of the plugin stays inside it, is written to `aimp_subsonic.log`, and the plugin carries on.
- Damaged server answers and cache files are recognised and skipped.
- The tests also run under AddressSanitizer, and the parsers are fuzzed on every build.

## [2.0.0] - 2026-12-17

Плагин переработан для AIMP 6. Сборки для x64 и x86.

- **Локальный индекс медиатеки:** разделы и поиск отвечают мгновенно, AIMP остаётся отзывчивым при медленном или недоступном сервере.
- Индекс обновляется сам: при запуске и каждые десять минут, с полной загрузкой после нового сканирования на сервере. Прерванная загрузка оставляет медиатеку прежней и объясняет причину.
- Новые разделы: недавно добавленные и жанры.
- Подменю `Subsonic` с командами «Обновить медиатеку», «Импортировать плейлисты сервера» и «Настройки».
- Новые настройки: сообщать серверу о прослушанных треках, автоматически обновлять медиатеку.
- Русский интерфейс рядом с английским и китайским; ошибки подключения объясняются словами.
- Страница настроек в стиле AIMP, для любого масштаба интерфейса, с выбором формата потока и проверкой подключения.
- Обложки в режимах эскизов и групп; импортированные плейлисты сгруппированы по альбомам, а плейлисты с вашими файлами остаются вашими.
- Прослушивание засчитывается после половины трека или четырёх минут.
- Кэш, обложки и журнал лежат в профиле AIMP (`aimp_subsonic`); старый кэш копируется один раз.
- Пароль хранится только в зашифрованном виде, а команда копирования ссылок с токеном убрана.

### English

The plugin reworked for AIMP 6. Built for x64 and x86.

- **A local index of the library:** sections and search answer at once, and AIMP stays responsive when the server is slow or out of reach.
- The index keeps itself current: at start and every ten minutes, with a full load after a new scan on the server. A load cut short leaves the library as it was and says why.
- New sections: Recently added and Genres.
- One `Subsonic` submenu with Refresh library, Import server playlists and Settings.
- New settings: report played tracks to the server, keep the library up to date automatically.
- Russian interface next to English and Chinese; connection errors are explained in words.
- A settings page in AIMP's own style, for every interface scale, with a choice of stream format and a connection test.
- Covers in the thumbnail and group views; imported playlists are grouped by album, and playlists holding your own files stay yours.
- A play counts after half the track or four minutes.
- Cache, covers and log are in the AIMP profile folder (`aimp_subsonic`); the old cache is copied once.
- The password is kept in encrypted form only, and the command that copied links with the login token is gone.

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

[2.1.0]: https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/compare/v2.0.4...v2.1.0
[2.0.4]: https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/compare/v2.0.3...v2.0.4
[2.0.3]: https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/compare/v2.0.2...v2.0.3
[2.0.2]: https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/compare/v2.0.1...v2.0.2
[2.0.1]: https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/compare/v2.0.0...v2.0.1
[2.0.0]: https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/tag/v2.0.0
