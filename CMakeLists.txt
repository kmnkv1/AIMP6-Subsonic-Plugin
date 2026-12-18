cmake_minimum_required(VERSION 3.21)

project(AimpSubsonicPlugin LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32)
  message(FATAL_ERROR "AIMP plugins can only be built for Windows.")
endif()

set(AIMP_SDK_DIR "" CACHE PATH "Path to the extracted AIMP SDK root, for example C:/SDK/AIMP_v6.00")
set(AIMP_SDK_AUTO_DOWNLOAD ON CACHE BOOL "Download the official AIMP SDK v6.00 if it is not found locally")

set(_aimp_sdk_candidates
  "${AIMP_SDK_DIR}"
  "$ENV{AIMP_SDK_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/aimp_sdk"
  "${CMAKE_BINARY_DIR}/_deps/aimp_sdk_v600"
  "$ENV{TEMP}/aimp_sdk_v600"
  "$ENV{TMP}/aimp_sdk_v600"
)

foreach(_candidate IN LISTS _aimp_sdk_candidates)
  if(_candidate AND EXISTS "${_candidate}/Sources/Cpp/apiPlugin.h")
    set(AIMP_SDK_DIR "${_candidate}" CACHE PATH "Path to the extracted AIMP SDK root" FORCE)
    break()
  endif()
endforeach()

if((NOT AIMP_SDK_DIR OR NOT EXISTS "${AIMP_SDK_DIR}/Sources/Cpp/apiPlugin.h") AND AIMP_SDK_AUTO_DOWNLOAD)
  set(_aimp_sdk_zip "${CMAKE_BINARY_DIR}/_deps/aimp_sdk_v600.zip")
  set(_aimp_sdk_extract "${CMAKE_BINARY_DIR}/_deps/aimp_sdk_v600")
  file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/_deps")
  message(STATUS "Downloading AIMP SDK v6.00...")
  # aimp.ru republishes the SDK zip in place. Verify any new checksum against
  # the official SDK download page before updating this pin.
  file(DOWNLOAD
    "https://aimp.ru/?do=download.file&id=35"
    "${_aimp_sdk_zip}"
    EXPECTED_HASH SHA256=617bcd6fba15a4d1f7f8e679b43d17d816a2e651eafec8f36043c3fab0f84c6d
    TLS_VERIFY ON
    SHOW_PROGRESS
  )
  file(ARCHIVE_EXTRACT INPUT "${_aimp_sdk_zip}" DESTINATION "${_aimp_sdk_extract}")
  if(EXISTS "${_aimp_sdk_extract}/Sources/Cpp/apiPlugin.h")
    set(AIMP_SDK_DIR "${_aimp_sdk_extract}" CACHE PATH "Path to the extracted AIMP SDK root" FORCE)
  endif()
endif()

if(NOT AIMP_SDK_DIR OR NOT EXISTS "${AIMP_SDK_DIR}/Sources/Cpp/apiPlugin.h")
  message(FATAL_ERROR "AIMP SDK was not found. Set AIMP_SDK_DIR to the extracted AIMP SDK root or enable AIMP_SDK_AUTO_DOWNLOAD.")
endif()

set(AIMP_SDK_CPP_DIR "${AIMP_SDK_DIR}/Sources/Cpp")
message(STATUS "Using AIMP SDK: ${AIMP_SDK_DIR}")

add_library(aimp_subsonic SHARED
  src/AimpPlugin.cpp
  src/AimpString.cpp
  src/ComBase.cpp
  src/Config.cpp
  src/Diagnostics.cpp
  src/DllMain.cpp
  src/LibraryIndex.cpp
  src/PlaybackTracker.cpp
  src/PlaylistBridge.cpp
  src/SimpleJson.cpp
  src/SubsonicAlbumArtProvider.cpp
  src/SubsonicClient.cpp
  src/SubsonicFileInfoProvider.cpp
  src/SubsonicMusicLibrary.cpp
  src/SubsonicOptionsFrame.cpp
  src/Url.cpp
  src/Version.rc
  src/Worker.cpp
  src/i18n.cpp
)

target_include_directories(aimp_subsonic PRIVATE
  "${AIMP_SDK_CPP_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(aimp_subsonic PRIVATE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
  UNICODE
  _UNICODE
)

target_link_libraries(aimp_subsonic PRIVATE
  winhttp
  advapi32
  crypt32
  shell32
  ole32
  uxtheme
)

set_target_properties(aimp_subsonic PROPERTIES
  OUTPUT_NAME "aimp_subsonic"
)

if(MSVC)
  # Release ZIPs ship only the plugin DLL, without the Visual C++ Redistributable.
  set_property(TARGET aimp_subsonic PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_options(aimp_subsonic PRIVATE /W4 /permissive- /EHsc /utf-8)
  target_compile_options(aimp_subsonic PRIVATE /wd4100)
endif()

add_executable(aimp_subsonic_load_tests EXCLUDE_FROM_ALL tests/PluginLoadTests.cpp)
target_include_directories(aimp_subsonic_load_tests PRIVATE "${AIMP_SDK_CPP_DIR}")

# Everything that can be exercised without a running AIMP.
set(_logic_sources
  src/AimpString.cpp
  src/ComBase.cpp
  src/Config.cpp
  src/Diagnostics.cpp
  src/LibraryIndex.cpp
  src/PlaybackTracker.cpp
  src/PlaylistBridge.cpp
  src/SimpleJson.cpp
  src/SubsonicClient.cpp
  src/Url.cpp
  src/i18n.cpp
)
add_executable(aimp_subsonic_logic_tests EXCLUDE_FROM_ALL tests/LogicTests.cpp src/Worker.cpp ${_logic_sources})

target_include_directories(aimp_subsonic_logic_tests PRIVATE
  "${AIMP_SDK_CPP_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(aimp_subsonic_logic_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_link_libraries(aimp_subsonic_logic_tests PRIVATE winhttp advapi32 crypt32 user32 ws2_32)

if(MSVC)
  target_compile_options(aimp_subsonic_logic_tests PRIVATE /W4 /permissive- /EHsc /utf-8 /wd4100)
endif()

# The options page in a plain window: layout at each scale, load, save, cancel.
add_executable(aimp_subsonic_options_tests EXCLUDE_FROM_ALL
  tests/OptionsFrameTests.cpp
  src/AimpString.cpp
  src/ComBase.cpp
  src/Config.cpp
  src/Diagnostics.cpp
  src/SimpleJson.cpp
  src/SubsonicOptionsFrame.cpp
  src/Url.cpp
  src/i18n.cpp
)
target_include_directories(aimp_subsonic_options_tests PRIVATE "${AIMP_SDK_CPP_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(aimp_subsonic_options_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_link_libraries(aimp_subsonic_options_tests PRIVATE advapi32 crypt32 user32 gdi32 uxtheme)
if(MSVC)
  target_compile_options(aimp_subsonic_options_tests PRIVATE /W4 /permissive- /EHsc /utf-8 /wd4100)
endif()

add_executable(aimp_subsonic_json_tests EXCLUDE_FROM_ALL
  tests/SimpleJsonNavidromeTests.cpp
  src/SimpleJson.cpp
  src/Url.cpp
)

target_include_directories(aimp_subsonic_json_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(aimp_subsonic_json_tests PRIVATE
  advapi32
)

if(MSVC)
  target_compile_options(aimp_subsonic_json_tests PRIVATE /W4 /permissive- /EHsc)
endif()

add_executable(aimp_subsonic_security_tests EXCLUDE_FROM_ALL
  tests/SecurityTests.cpp
  src/AimpString.cpp
  src/ComBase.cpp
  src/Config.cpp
  src/Diagnostics.cpp
  src/SimpleJson.cpp
  src/Url.cpp
)

target_include_directories(aimp_subsonic_security_tests PRIVATE
  "${AIMP_SDK_CPP_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(aimp_subsonic_security_tests PRIVATE
  advapi32
  crypt32
  user32
)

if(MSVC)
  target_compile_options(aimp_subsonic_security_tests PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()

# Checks for the test programs only; the plugin DLL is never built with a sanitizer.
option(AIMP_SUBSONIC_SANITIZE "Build the test programs with AddressSanitizer (MSVC, x64)" OFF)
option(AIMP_SUBSONIC_FUZZ "Add the libFuzzer target aimp_subsonic_fuzz (MSVC, x64)" OFF)

if(AIMP_SUBSONIC_FUZZ AND MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  add_executable(aimp_subsonic_fuzz EXCLUDE_FROM_ALL tests/FuzzParsers.cpp ${_logic_sources})
  target_include_directories(aimp_subsonic_fuzz PRIVATE "${AIMP_SDK_CPP_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_compile_definitions(aimp_subsonic_fuzz PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
  target_compile_options(aimp_subsonic_fuzz PRIVATE /EHsc /utf-8 /fsanitize=fuzzer)
  target_link_libraries(aimp_subsonic_fuzz PRIVATE winhttp advapi32 crypt32 user32)
  set_property(TARGET aimp_subsonic_fuzz PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()

if((AIMP_SUBSONIC_SANITIZE OR AIMP_SUBSONIC_FUZZ) AND MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(_sanitized aimp_subsonic_logic_tests aimp_subsonic_json_tests aimp_subsonic_security_tests aimp_subsonic_options_tests)
  if(TARGET aimp_subsonic_fuzz)
    list(APPEND _sanitized aimp_subsonic_fuzz)
  endif()
  get_filename_component(_msvc_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
  foreach(_target IN LISTS _sanitized)
    target_compile_options(${_target} PRIVATE /fsanitize=address /Zi)
    target_link_options(${_target} PRIVATE /DEBUG /INCREMENTAL:NO)
    # The sanitizer's runtime DLL lives next to the compiler; the test needs it next to itself.
    add_custom_command(TARGET ${_target} POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_msvc_bin}/clang_rt.asan_dynamic-x86_64.dll" "$<TARGET_FILE_DIR:${_target}>")
  endforeach()
endif()
