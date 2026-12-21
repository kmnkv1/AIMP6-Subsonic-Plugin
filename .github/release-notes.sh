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

## Install

> [!IMPORTANT]
> AIMP 5.40 or AIMP 6.

- **New install:** download \`aimp_subsonic-$tag.aimppack\` below and open it (double-click, or drop it on AIMP). AIMP installs the plugin for 32-bit and 64-bit alike and offers to restart.
- **Update:** from 2.0.2 on, the plugin offers new versions itself: \`Utilities → Subsonic → Install update\`. Older versions: open the package as above; settings and the password are kept.
- **By hand:** close AIMP, take the zip for your AIMP (x64 or x86) and copy \`aimp_subsonic.dll\` to \`AIMP\\Plugins\\aimp_subsonic\\\`.

Then enter your server in \`Preferences → Plugins → Subsonic\`. Full guide: [README]($repo/blob/$tag/README.md) · [на русском]($repo/blob/$tag/README.ru.md)

## SHA-256

| File | SHA-256 |
| --- | --- |
EOF
for f in "$@"; do
    echo "| \`$(basename "$f")\` | \`$(sha256sum "$f" | cut -d' ' -f1)\` |"
done
echo
echo "**Full changelog:** [CHANGELOG.md]($repo/blob/$tag/CHANGELOG.md)"
