# The version is written in src/Version.h. The newest CHANGELOG.md entry and,
# when a tag is built, the tag name (vX.Y.Z) must say the same.
# Usage: check-version.ps1 [-Tag v2.0.0]
param([string]$Tag = '')
$root = Split-Path $PSScriptRoot -Parent
$header = Get-Content (Join-Path $root 'src/Version.h') -Raw
$parts = foreach ($name in 'MAJOR', 'MINOR', 'PATCH') {
    if ($header -notmatch "#define AIMP_SUBSONIC_$name (\d+)") { throw "src/Version.h: AIMP_SUBSONIC_$name not found" }
    $Matches[1]
}
$version = $parts -join '.'
$entry = (Get-Content (Join-Path $root 'CHANGELOG.md')) -match '^## ' | Select-Object -First 1
if ($entry -notmatch "^## \[?$([regex]::Escape($version))\]?(\s|$)") {
    throw "CHANGELOG.md starts with '$entry', src/Version.h says $version"
}
if ($Tag -and $Tag -ne "v$version") {
    throw "Tag $Tag, src/Version.h says $version"
}
"Version ${version}: header, changelog$(if ($Tag) { ' and tag' }) agree."
