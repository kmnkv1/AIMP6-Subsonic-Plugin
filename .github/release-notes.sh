#!/usr/bin/env bash
# Release notes for a tag: its CHANGELOG.md section, how to install, and the SHA-256 of the release files.
# Usage: release-notes.sh v2.0.2 file... > notes.md
set -euo pipefail
tag=$1; shift
ver=${tag#v}
repo=https://github.com/kmnkv1/AIMP6-Subsonic-Plugin
section=$(awk -v h="## [$ver]" 'index($0, "## ") == 1 { p = index($0, h) == 1; next } p' "$(dirname "$0")/../CHANGELOG.md")
[ -n "$section" ] || { echo "CHANGELOG.md has no section [$ver]" >&2; exit 1; }

cat <<EOF
$section

## Установка

> [!IMPORTANT]
> AIMP 6 или AIMP 5.40.

- **Впервые:** скачайте \`aimp_subsonic-$tag.aimppack\` ниже и откройте его (двойной щелчок или перетащите на AIMP). Один пакет для 32- и 64-битного AIMP.
- **Обновление:** плагин сам предложит новую версию: \`Утилиты → Subsonic → Установить обновление\`. Настройки и пароль сохраняются.
- **Вручную:** закройте AIMP, возьмите zip под свой AIMP (x64 или x86) и скопируйте \`aimp_subsonic.dll\` в \`AIMP\\Plugins\\aimp_subsonic\\\`.

Затем укажите сервер в \`Настройки → Плагины → Subsonic\`. [Полное описание]($repo/blob/$tag/README.md)

<details>
<summary><b>Install (English)</b></summary>

For AIMP 6 or AIMP 5.40.

- **New install:** download \`aimp_subsonic-$tag.aimppack\` below and open it (double-click, or drop it on AIMP). One package for 32-bit and 64-bit AIMP.
- **Update:** the plugin offers new versions itself: \`Utilities → Subsonic → Install update\`. Settings and the password are kept.
- **By hand:** close AIMP, take the zip for your AIMP (x64 or x86) and copy \`aimp_subsonic.dll\` to \`AIMP\\Plugins\\aimp_subsonic\\\`.

Then enter your server in \`Preferences → Plugins → Subsonic\`. [Full guide]($repo/blob/$tag/README.en.md)

</details>

## SHA-256

| Файл / File | SHA-256 |
| --- | --- |
EOF
for f in "$@"; do
    echo "| \`$(basename "$f")\` | \`$(sha256sum "$f" | cut -d' ' -f1)\` |"
done
echo
echo "**Вся история / Full changelog:** [CHANGELOG.md]($repo/blob/$tag/CHANGELOG.md)"
