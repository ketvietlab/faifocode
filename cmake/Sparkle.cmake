# ADR 0019: in-app updates for the macOS Desktop through Sparkle 2.
#
# A build offers updates only when both the appcast URL and the matching EdDSA public key are
# configured. Otherwise Sparkle is neither downloaded nor bundled, and Settings → Updates says
# that this build is not configured. The private signing key never enters this repository or
# the build: release tooling signs archives outside CMake (packaging/macos/publish-update.sh).
set(FAIFOCODE_UPDATE_FEED_URL "" CACHE STRING
    "HTTPS appcast URL compiled into FaifoCode Pro.app; empty disables in-app updates")
set(FAIFOCODE_UPDATE_PUBLIC_ED_KEY "" CACHE STRING
    "Base64 Ed25519 public key that verifies update archives; required with the feed URL")
set(FAIFOCODE_UPDATE_CHANNEL "" CACHE STRING
    "staging or production; required for a macOS build with in-app updates")
option(FAIFOCODE_REQUIRE_UPDATES "Require in-app updates for this release build" OFF)
set(FAIFOCODE_SPARKLE_ARCHIVE "" CACHE FILEPATH
    "Local copy of the pinned Sparkle release archive, for offline builds")

set(faifocode_sparkle_version "2.10.0")
set(faifocode_sparkle_sha256
    "c2bf58aa8387266ac179357b1415d6f2635f044da8be41042af32425dae6da0c")

set(FAIFOCODE_UPDATES_ENABLED OFF)
if(FAIFOCODE_UPDATE_FEED_URL STREQUAL "" AND FAIFOCODE_UPDATE_PUBLIC_ED_KEY STREQUAL "")
    if(FAIFOCODE_REQUIRE_UPDATES)
        message(FATAL_ERROR "This build requires FAIFOCODE_UPDATE_FEED_URL and FAIFOCODE_UPDATE_PUBLIC_ED_KEY")
    endif()
    message(STATUS "FaifoCode in-app updates: disabled (no FAIFOCODE_UPDATE_FEED_URL)")
    return()
endif()
if(FAIFOCODE_UPDATE_FEED_URL STREQUAL "" OR FAIFOCODE_UPDATE_PUBLIC_ED_KEY STREQUAL "")
    message(FATAL_ERROR
        "FAIFOCODE_UPDATE_FEED_URL and FAIFOCODE_UPDATE_PUBLIC_ED_KEY must be set together")
endif()
# Info.plist embeds the URL verbatim, so it must not need XML escaping.
if(NOT FAIFOCODE_UPDATE_FEED_URL MATCHES "^https://[A-Za-z0-9.-]+(:[0-9]+)?(/[A-Za-z0-9._~%/-]*)?$")
    message(FATAL_ERROR "FAIFOCODE_UPDATE_FEED_URL must be an https:// URL without a query")
endif()
# An Ed25519 public key is 32 bytes: 43 base64 characters plus one padding character. CMake
# regular expressions have no {n} repetition, so the length is checked separately.
string(LENGTH "${FAIFOCODE_UPDATE_PUBLIC_ED_KEY}" faifocode_update_key_length)
if(NOT faifocode_update_key_length EQUAL 44
   OR NOT FAIFOCODE_UPDATE_PUBLIC_ED_KEY MATCHES "^[A-Za-z0-9+/]+=$")
    message(FATAL_ERROR
        "FAIFOCODE_UPDATE_PUBLIC_ED_KEY must be the base64 public key printed by Sparkle's "
        "generate_keys, never the private key")
endif()
if(NOT APPLE)
    if(FAIFOCODE_REQUIRE_UPDATES)
        message(FATAL_ERROR "This build requires macOS for Sparkle updates")
    endif()
    message(STATUS "FaifoCode in-app updates: not available on this platform")
    return()
endif()

include("${CMAKE_CURRENT_LIST_DIR}/FaifoCodeUpdateScope.cmake")
faifocode_verify_update_scope("${FAIFOCODE_UPDATE_FEED_URL}" "${FAIFOCODE_UPDATE_CHANNEL}"
    "${CMAKE_OSX_ARCHITECTURES}")

include(FetchContent)
if(FAIFOCODE_SPARKLE_ARCHIVE)
    set(faifocode_sparkle_url "${FAIFOCODE_SPARKLE_ARCHIVE}")
else()
    set(faifocode_sparkle_url
        "https://github.com/sparkle-project/Sparkle/releases/download/${faifocode_sparkle_version}/Sparkle-${faifocode_sparkle_version}.tar.xz")
endif()
# The release archive has no CMake project; SOURCE_SUBDIR only keeps MakeAvailable from
# looking for one.
FetchContent_Declare(faifocode_sparkle
    URL "${faifocode_sparkle_url}"
    URL_HASH "SHA256=${faifocode_sparkle_sha256}"
    SOURCE_SUBDIR "no-cmake-project"
)
FetchContent_MakeAvailable(faifocode_sparkle)

set(FAIFOCODE_SPARKLE_DIR "${faifocode_sparkle_SOURCE_DIR}")
set(FAIFOCODE_SPARKLE_FRAMEWORK "${FAIFOCODE_SPARKLE_DIR}/Sparkle.framework")
if(NOT EXISTS "${FAIFOCODE_SPARKLE_FRAMEWORK}/Versions/B/Sparkle")
    message(FATAL_ERROR "Sparkle ${faifocode_sparkle_version} archive has no Sparkle.framework")
endif()

add_library(faifocode_sparkle INTERFACE)
target_compile_options(faifocode_sparkle INTERFACE "-F${FAIFOCODE_SPARKLE_DIR}")
target_link_options(faifocode_sparkle INTERFACE "-F${FAIFOCODE_SPARKLE_DIR}")
target_link_libraries(faifocode_sparkle INTERFACE "-framework Sparkle")

# Build-tree executables (including tests) load the unpacked framework; installation replaces
# this with the bundle's Contents/Frameworks.
list(APPEND CMAKE_BUILD_RPATH "${FAIFOCODE_SPARKLE_DIR}")

set(FAIFOCODE_UPDATES_ENABLED ON)
message(STATUS "FaifoCode in-app updates: Sparkle ${faifocode_sparkle_version} (${FAIFOCODE_UPDATE_CHANNEL}/${CMAKE_OSX_ARCHITECTURES})")
