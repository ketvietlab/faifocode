# MSIX package of the Pro desktop for the Microsoft Store:
#   cmake --build --preset release                 # build every target first
#   cmake --build --preset release --target msix   # -> FaifoCode-<version>-windows-<arch>.msix
# The target installs the Runtime component into a fresh staging folder (the same tree the ZIP
# carries), adds AppxManifest.xml and the logos, and packs the folder with MakeAppx. The package is
# unsigned: the Store signs it on submission (docs/release-process.md).
# Included from packaging/CMakeLists.txt on Windows when the desktop is built.

if(NOT TARGET faifocode_pro)
    return()
endif()

# The identity the Store assigned to the FaifoCode product (Partner Center, Product identity).
set(FAIFOCODE_MSIX_IDENTITY_NAME "KETVIETJSC.FaifoCode" CACHE STRING
    "Package/Identity/Name of the Store product")
set(FAIFOCODE_MSIX_PUBLISHER "CN=096EBED5-6A7E-4315-872D-E60165A110A3" CACHE STRING
    "Package/Identity/Publisher of the Store product")
set(FAIFOCODE_MSIX_PUBLISHER_DISPLAY_NAME "KET VIET JSC" CACHE STRING
    "Package/Properties/PublisherDisplayName of the Store product")

# The Store requires a four-part version whose last part is 0.
set(FAIFOCODE_MSIX_VERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}.0")
string(TOUPPER "${CMAKE_SYSTEM_PROCESSOR}" faifocode_msix_processor)
if(faifocode_msix_processor MATCHES "^(AMD64|X86_64)$")
    set(FAIFOCODE_MSIX_ARCHITECTURE "x64")
elseif(faifocode_msix_processor MATCHES "^(ARM64|AARCH64)$")
    set(FAIFOCODE_MSIX_ARCHITECTURE "arm64")
else()
    message(STATUS "MSIX: no package for processor ${CMAKE_SYSTEM_PROCESSOR}")
    return()
endif()

# The Visual Studio developer environment puts the Windows SDK bin folder on PATH.
find_program(FAIFOCODE_MAKEAPPX makeappx
    HINTS "$ENV{WindowsSdkVerBinPath}/x64" "$ENV{WindowsSdkVerBinPath}")
if(NOT FAIFOCODE_MAKEAPPX)
    message(STATUS "MSIX: makeappx not found (Windows SDK); the msix target is not available")
    return()
endif()

set(faifocode_msix_dir "${CMAKE_BINARY_DIR}/msix")
configure_file("${CMAKE_CURRENT_LIST_DIR}/msix/AppxManifest.xml.in"
    "${faifocode_msix_dir}/AppxManifest.xml" @ONLY)

add_custom_target(msix
    COMMAND "${CMAKE_COMMAND}"
        "-DBUILD_DIR=${CMAKE_BINARY_DIR}"
        "-DSTAGE=${faifocode_msix_dir}/stage"
        "-DMANIFEST=${faifocode_msix_dir}/AppxManifest.xml"
        "-DASSETS=${CMAKE_CURRENT_LIST_DIR}/msix/Assets"
        "-DMAKEAPPX=${FAIFOCODE_MAKEAPPX}"
        "-DOUTPUT=${CMAKE_BINARY_DIR}/FaifoCode-${PROJECT_VERSION}-windows-${FAIFOCODE_MSIX_ARCHITECTURE}.msix"
        -P "${CMAKE_CURRENT_LIST_DIR}/MsixPack.cmake"
    USES_TERMINAL
    VERBATIM
)
add_dependencies(msix faifocode_pro)
foreach(faifocode_msix_program IN ITEMS faifoengine faifoctl faifocode_job_executor)
    if(TARGET ${faifocode_msix_program})
        add_dependencies(msix ${faifocode_msix_program})
    endif()
endforeach()
