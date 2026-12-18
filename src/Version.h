#pragma once

// The one place the version is written. The DLL's version resource, the plugin
// name in AIMP and the User-Agent come from here; CI checks the changelog and
// the release tag against it.
#define AIMP_SUBSONIC_MAJOR 2
#define AIMP_SUBSONIC_MINOR 0
#define AIMP_SUBSONIC_PATCH 2

#define AIMP_SUBSONIC_TEXT_(x) #x
#define AIMP_SUBSONIC_TEXT(x) AIMP_SUBSONIC_TEXT_(x)
#define AIMP_SUBSONIC_VERSION_A \
    AIMP_SUBSONIC_TEXT(AIMP_SUBSONIC_MAJOR) "." AIMP_SUBSONIC_TEXT(AIMP_SUBSONIC_MINOR) "." AIMP_SUBSONIC_TEXT(AIMP_SUBSONIC_PATCH)
#define AIMP_SUBSONIC_VERSION L"" AIMP_SUBSONIC_VERSION_A
#define AIMP_SUBSONIC_USER_AGENT L"AIMP Subsonic/" AIMP_SUBSONIC_VERSION_A
