# Porto Faifo Sans and Porto Faifo Mono 1.3.0, SIL OFL 1.1, from the official release archives,
# pinned by SHA-256. Sans is the interface face, Mono the code and terminal face.
include(FetchContent)

set(FAIFOCODE_PORTO_FAIFO_SANS_ARCHIVE "" CACHE FILEPATH
    "Local copy of the pinned PFSans-1.3.0.zip for offline builds")
set(FAIFOCODE_PORTO_FAIFO_MONO_ARCHIVE "" CACHE FILEPATH
    "Local copy of the pinned PFMono-1.3.0.zip for offline builds")
set(faifocode_porto_faifo_release "https://github.com/ketvietlab/porto-faifo/releases/download/v1.3.0")
if(FAIFOCODE_PORTO_FAIFO_SANS_ARCHIVE)
    set(faifocode_porto_faifo_sans_url "${FAIFOCODE_PORTO_FAIFO_SANS_ARCHIVE}")
else()
    set(faifocode_porto_faifo_sans_url "${faifocode_porto_faifo_release}/PFSans-1.3.0.zip")
endif()
if(FAIFOCODE_PORTO_FAIFO_MONO_ARCHIVE)
    set(faifocode_porto_faifo_mono_url "${FAIFOCODE_PORTO_FAIFO_MONO_ARCHIVE}")
else()
    set(faifocode_porto_faifo_mono_url "${faifocode_porto_faifo_release}/PFMono-1.3.0.zip")
endif()
FetchContent_Declare(faifocode_porto_faifo_sans
    URL "${faifocode_porto_faifo_sans_url}"
    URL_HASH SHA256=3e800ff7d79dff94083e08e8beebdce1359721c305d02124bcb6c1ce06faeceb
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR no-cmake-project
)
FetchContent_Declare(faifocode_porto_faifo_mono
    URL "${faifocode_porto_faifo_mono_url}"
    URL_HASH SHA256=90647503b45f19f3756b88ac5592ace9d87155c6f49abc871aaf02facfc61a1f
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR no-cmake-project
)
FetchContent_MakeAvailable(faifocode_porto_faifo_sans faifocode_porto_faifo_mono)

set_property(GLOBAL PROPERTY FAIFOCODE_CM_PORTO_FAIFO_SANS_DIR "${faifocode_porto_faifo_sans_SOURCE_DIR}")
set_property(GLOBAL PROPERTY FAIFOCODE_CM_PORTO_FAIFO_MONO_DIR "${faifocode_porto_faifo_mono_SOURCE_DIR}")

# Compiles five Porto Faifo Sans faces (Light to Bold) and Porto Faifo Mono Regular, Medium
# and Bold, with the font licence, into `target` under :/faifocode/fonts (PortoFaifoSans-<Style>.ttf,
# TTF/PortoFaifoMono-<Style>.ttf, OFL.txt). A static library must Q_INIT_RESOURCE(<resource_name>) and
# <resource_name>_mono before reading them.
function(faifocode_cm_add_bundled_fonts target resource_name)
    get_property(sans GLOBAL PROPERTY FAIFOCODE_CM_PORTO_FAIFO_SANS_DIR)
    get_property(mono GLOBAL PROPERTY FAIFOCODE_CM_PORTO_FAIFO_MONO_DIR)
    qt_add_resources(${target} ${resource_name}
        PREFIX "/faifocode/fonts"
        BASE "${sans}/TTF"
        FILES
            "${sans}/TTF/PortoFaifoSans-Light.ttf"
            "${sans}/TTF/PortoFaifoSans-Regular.ttf"
            "${sans}/TTF/PortoFaifoSans-Medium.ttf"
            "${sans}/TTF/PortoFaifoSans-SemiBold.ttf"
            "${sans}/TTF/PortoFaifoSans-Bold.ttf"
    )
    qt_add_resources(${target} ${resource_name}_mono
        PREFIX "/faifocode/fonts"
        BASE "${mono}"
        FILES
            "${mono}/TTF/PortoFaifoMono-Regular.ttf"
            "${mono}/TTF/PortoFaifoMono-Medium.ttf"
            "${mono}/TTF/PortoFaifoMono-Bold.ttf"
            "${mono}/OFL.txt"
    )
endfunction()
