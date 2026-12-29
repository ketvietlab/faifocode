add_library(faifocode_remote STATIC
    src/AttachmentQuote.cpp
    src/AttachmentQuote.h
    src/BrowserTabClient.cpp
    src/BrowserTabClient.h
    src/DaemonCredentialFile.cpp
    src/DaemonCredentialFile.h
    src/DaemonPaths.cpp
    src/DaemonPaths.h
    src/OwnerOnlyAccess.cpp
    src/OwnerOnlyAccess.h
    src/DaemonClient.cpp
    src/DaemonClient.h
    src/DaemonClock.cpp
    src/DaemonClock.h
    src/Schedule.cpp
    src/Schedule.h
    src/DaemonMachineBackend.cpp
    src/DaemonMachineBackend.h
    src/MachineBackend.h
    src/MachineAttachmentUpload.cpp
    src/MachineAttachmentUpload.h
    src/MachineImageStage.cpp
    src/MachineImageStage.h
    src/MachineBackend.cpp
    src/MachineLargeEvents.cpp
    src/MachineLargeEvents.h
    src/MachineRows.cpp
    src/MachineRows.h
    src/SidebarRepository.cpp
    src/SidebarRepository.h
    src/SessionCatalogReader.cpp
    src/SessionCatalogReader.h
    src/LargeEventReassembler.cpp
    src/LargeEventReassembler.h
    src/TranscriptVisibility.cpp
    src/TranscriptVisibility.h
)
target_compile_definitions(faifocode_remote PRIVATE
    FAIFOCODE_AUTO_UPGRADE_DAEMON=$<BOOL:${FAIFOCODE_AUTO_UPGRADE_DAEMON}>)
# Gui for the QImage of a browser page's picture (BrowserTabClient).
target_link_libraries(faifocode_remote PUBLIC Qt6::Core Qt6::Gui Qt6::Network faifocode_product_version)
target_link_libraries(faifocode_remote PRIVATE FaifoCodeCM::core faifocode_tool_locations)
if(WIN32)
    target_link_libraries(faifocode_remote PRIVATE advapi32)
endif()
target_include_directories(faifocode_remote PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_remote)

# The terminals of a Linux machine, as a backend of the shared terminal. Apart from
# faifocode_remote, which the daemon links without the terminal, and only with the desktop: a
# headless build has no terminal.
if(FAIFOCODE_BUILD_DESKTOP)
    add_library(faifocode_remote_terminal STATIC
        src/terminal/DaemonPtyBackend.cpp
        src/terminal/DaemonPtyBackend.h
    )
    target_link_libraries(faifocode_remote_terminal PUBLIC
        faifocode_remote FaifoCodeCM::terminal_core)
    faifocode_enable_warnings(faifocode_remote_terminal)
endif()

# T-56: a team's language, and the team texts in each translated language. Shared by the
# daemon, which writes a team's Updates and decisions, and the desktop team page.
add_library(faifocode_team_language STATIC
    src/TeamLanguage.cpp
    src/TeamLanguage.h
)
target_link_libraries(faifocode_team_language PUBLIC Qt6::Core)
target_include_directories(faifocode_team_language PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_team_language)
# Only lrelease runs in the build. `cmake --build <dir> --target faifocode_team_language_lupdate`
# refreshes the .ts files from the team sources, in the one "Team" context the translator
# reads (ADR 0120, docs/development.md).
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND AND TARGET Qt6::lupdate)
    add_custom_target(faifocode_team_language_lupdate
        COMMAND Python3::Interpreter
            "${CMAKE_CURRENT_SOURCE_DIR}/translations/update_team_translations.py"
            "$<TARGET_FILE:Qt6::lupdate>" "${CMAKE_CURRENT_SOURCE_DIR}/../.."
            "${CMAKE_CURRENT_SOURCE_DIR}/translations/faifocode_teams_vi.ts"
        VERBATIM)
endif()
qt_add_lrelease(TS_FILES translations/faifocode_teams_vi.ts
    QM_FILES_OUTPUT_VARIABLE faifocode_team_qm_files)
qt_add_resources(faifocode_team_language faifocode_team_translations
    PREFIX "/faifocode/i18n"
    BASE "${CMAKE_CURRENT_BINARY_DIR}"
    FILES ${faifocode_team_qm_files})

# Control v2 primitives with keys passed in (canonical data, base64url, key fingerprints,
# Ed25519): QtCore and OpenSSL only, no credential storage, network or IPC.
add_library(faifocode_control_crypto_primitives STATIC
    src/cloud/CryptoPrimitives.cpp src/cloud/CryptoPrimitives.h
    src/cloud/OpenSslProvider.cpp src/cloud/OpenSslProvider.h)
target_link_libraries(faifocode_control_crypto_primitives PUBLIC Qt6::Core OpenSSL::Crypto)
target_include_directories(faifocode_control_crypto_primitives PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
faifocode_enable_warnings(faifocode_control_crypto_primitives)

# Device keys, credential storage and browser sign-in, shared by the host daemon and a
# Desktop acting as a paired remote client.
add_library(faifocode_control_crypto STATIC
    src/cloud/CloudCrypto.cpp src/cloud/CloudCrypto.h
    src/cloud/WorktreeCatalogSeal.cpp src/cloud/WorktreeCatalogSeal.h
    src/cloud/CredentialStore.cpp src/cloud/CredentialStore.h
    src/cloud/CredentialBackend.cpp src/cloud/CredentialBackend.h
    src/cloud/BrowserSignIn.cpp src/cloud/BrowserSignIn.h
    src/cloud/ControlEndpoint.h src/cloud/HostPlatform.h)
target_link_libraries(faifocode_control_crypto PUBLIC Qt6::Core Qt6::Network OpenSSL::Crypto faifocode_remote
    faifocode_control_crypto_primitives)
target_include_directories(faifocode_control_crypto PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
faifocode_enable_warnings(faifocode_control_crypto)
if(APPLE)
    target_sources(faifocode_control_crypto PRIVATE src/cloud/KeychainCredentialBackend.cpp)
    target_link_libraries(faifocode_control_crypto PRIVATE "-framework Security" "-framework CoreFoundation")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Qt6 6.11 REQUIRED COMPONENTS DBus)
    target_sources(faifocode_control_crypto PRIVATE src/cloud/SecretServiceCredentialBackend.cpp)
    target_link_libraries(faifocode_control_crypto PRIVATE Qt6::DBus)
elseif(WIN32)
    target_sources(faifocode_control_crypto PRIVATE src/cloud/DpapiCredentialBackend.cpp)
    target_link_libraries(faifocode_control_crypto PRIVATE crypt32 advapi32)
endif()

# Independent backend for a Desktop acting as a paired remote client; no UI composition yet.
add_library(faifocode_remote_control STATIC
    src/control/ControlV2Client.h src/control/ControlV2Client.cpp
    src/control/ControlV2Authentication.cpp src/control/ControlV2Sessions.cpp
    src/control/ControlV2Content.h src/control/ControlV2Projection.cpp
    src/control/ControlV2Entitlements.cpp
    src/control/ControlV2Restore.cpp
    src/control/ControlV2Restore.h
    src/control/ControlV2Transcript.cpp
    src/control/ControlV2Worktrees.cpp
    src/control/CommandOutbox.h src/control/CommandOutbox.cpp
    src/control/RelayAccess.h
    src/control/RelayMachineAccess.cpp
    src/control/RelayMachineBackend.h src/control/RelayMachineBackend.cpp
    src/control/RelayMachineCommands.cpp src/control/RelayMachinePreparation.cpp
    src/control/RelayMachineStream.cpp
    src/control/ControlV2Capabilities.cpp
    src/control/RelayFrames.h src/control/RelayFrames.cpp
    src/control/RelayEventFeed.h src/control/RelayEventFeed.cpp
    src/control/RelayFrameLink.h src/control/RelayFrameLink.cpp
    src/control/RelayEventStream.h src/control/RelayEventStream.cpp)
target_link_libraries(faifocode_remote_control PUBLIC faifocode_control_crypto Qt6::Network
    Qt6::WebSockets)
target_include_directories(faifocode_remote_control PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
faifocode_enable_warnings(faifocode_remote_control)

# SSH route to a Linux host's daemon through the system OpenSSH client (docs/ssh-transport.md).
add_library(faifocode_remote_ssh STATIC
    src/ssh/KnownHostsFile.cpp src/ssh/KnownHostsFile.h
    src/ssh/SshHostKeys.cpp src/ssh/SshHostKeys.h
    src/ssh/SshProcess.h src/ssh/SshTunnel.cpp src/ssh/SshTunnel.h
    src/ssh/SshTunnelBridge.cpp src/ssh/SshTunnelHostKey.cpp
    src/ssh/SshInstallChannel.cpp
    src/ssh/DaemonRelease.cpp src/ssh/DaemonRelease.h
    src/ssh/SshDaemonInstaller.cpp src/ssh/SshDaemonInstaller.h
    src/ssh/SshDaemonDownload.cpp)
qt_add_resources(faifocode_remote_ssh "DaemonInstaller"
    PREFIX "/faifocode/ssh-install" BASE "src/ssh/install"
    FILES src/ssh/install/transaction.py)
target_link_libraries(faifocode_remote_ssh PUBLIC Qt6::Core Qt6::Network faifocode_product_version OpenSSL::Crypto)
target_link_libraries(faifocode_remote_ssh PRIVATE FaifoCodeCM::core)
target_include_directories(faifocode_remote_ssh PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
faifocode_enable_warnings(faifocode_remote_ssh)

# ADR 0119 machine backend for a Linux host over SshTunnel, with its persistent machine store.
add_library(faifocode_remote_ssh_backend STATIC
    src/ssh/SshMachineBackend.cpp src/ssh/SshMachineBackend.h
    src/ssh/SshMachineStore.cpp src/ssh/SshMachineStore.h)
target_link_libraries(faifocode_remote_ssh_backend PUBLIC faifocode_remote_ssh faifocode_remote)
target_link_libraries(faifocode_remote_ssh_backend PRIVATE FaifoCodeCM::core)
target_include_directories(faifocode_remote_ssh_backend PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
faifocode_enable_warnings(faifocode_remote_ssh_backend)
