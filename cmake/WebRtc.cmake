# Native daemon DataChannels (ADR 0025). Data only, pinned source, static linkage.
find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto SSL)

include_guard(GLOBAL)
include(FetchContent)

# libdatachannel 0.24.6 (MPL-2.0) with usrsctp (BSD-3-Clause) and plog (MIT). Media and
# libSRTP are left out: FaifoCode needs data channels only. The ICE backend is libjuice (MPL-2.0),
# which reaches TURN over UDP only.
set(NO_WEBSOCKET ON CACHE BOOL "" FORCE)
set(NO_MEDIA ON CACHE BOOL "" FORCE)
set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
set(NO_TESTS ON CACHE BOOL "" FORCE)
set(USE_NICE OFF CACHE BOOL "" FORCE)
# libjuice 1.7.4, which libdatachannel 0.24.6 pins, answers ICE checks carrying a zero tiebreaker
# with 400 Bad Request; libwebrtc sends exactly that from its TURN-over-TCP ports, so an iOS
# client relayed over TCP never connects. libjuice cb52376 is 1.7.4 plus only that fix (#356).
# Drop the checkout once a libdatachannel release pins libjuice 1.7.5 or later.
# Three patches fix faults that these pinned versions have; the daemon tests check each one.
# libdatachannel (PeerLinkTest):
# - the MTU is set before the DTLS transport starts to receive, or a server that reads the
#   ClientHello first fails the handshake and the link never opens (also in 0.25.0);
# - OpenSSL's per-thread error queue is emptied before SSL_read and SSL_write, or an error
#   left by closing one link closes another one (also in 0.25.0);
# - SctpTransport creation is serialised, or applying the answer while DTLS connects creates
#   two and the link closes (upstream a915a0616c);
# - Configuration::receiveGate stops the reading from SCTP and resumeReceive() goes on, so that a
#   full link slows its peer down without holding one of the library's threads.
# usrsctp (SctpRetransmissionTest): a send timer restarted while its handler waits for the
# association lock is counted once, or later data can be left without a retransmission
# timer and the link stalls for good.
# libjuice (PeerLinkTest), macOS only: an ephemeral dual-stack socket takes its port from IPv4
# first, or it can share the port of an IPv4 socket, hear nothing over IPv4 and fail ICE.
# Drop each part once a release has it.
# core.autocrlf keeps the checkout in LF, which the patch needs on Windows.
find_package(Git REQUIRED)
FetchContent_Declare(faifocode_libdatachannel
    GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
    GIT_TAG 6b1e2e620f1e37f0eafeee702eaea0043cb305fd # v0.24.6
    GIT_SUBMODULES deps/libjuice deps/usrsctp deps/plog
    GIT_SUBMODULES_RECURSE OFF
    GIT_CONFIG core.autocrlf=false
    PATCH_COMMAND "${GIT_EXECUTABLE}" checkout --quiet -- include/rtc/configuration.hpp
                  include/rtc/peerconnection.hpp src/peerconnection.cpp src/impl/dtlstransport.cpp
                  src/impl/peerconnection.cpp src/impl/peerconnection.hpp
                  src/impl/sctptransport.cpp src/impl/sctptransport.hpp
        COMMAND "${GIT_EXECUTABLE}" apply --ignore-space-change
                "${CMAKE_CURRENT_LIST_DIR}/patches/libdatachannel-transports.patch"
        COMMAND "${GIT_EXECUTABLE}" -C deps/usrsctp checkout --quiet --
                  usrsctplib/netinet/sctputil.c
        COMMAND "${GIT_EXECUTABLE}" -C deps/usrsctp apply --ignore-space-change
                "${CMAKE_CURRENT_LIST_DIR}/patches/usrsctp-send-timer-count.patch"
        COMMAND "${GIT_EXECUTABLE}" -C deps/libjuice fetch --quiet origin
                  cb523763255f241442da1fbdd72c498f33a54b35
        COMMAND "${GIT_EXECUTABLE}" -C deps/libjuice checkout --quiet
                cb523763255f241442da1fbdd72c498f33a54b35
        COMMAND "${GIT_EXECUTABLE}" -C deps/libjuice checkout --quiet -- src/udp.c
        COMMAND "${GIT_EXECUTABLE}" -C deps/libjuice apply --ignore-space-change
                "${CMAKE_CURRENT_LIST_DIR}/patches/libjuice-dual-stack-port.patch"
)
FetchContent_MakeAvailable(faifocode_libdatachannel)


# Product installers ship the linked daemon, not upstream development libraries or headers.
set_property(DIRECTORY "${faifocode_libdatachannel_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)

# faifocode_peer_link: the session-host independent half of apps/daemon/src/transport (ADR 0025),
# shared by the daemon (answering side) and processes that create the offer. It depends on QtCore
# and libdatachannel only. The files stay where they are; consumers include "transport/<file>.h".
if(NOT TARGET faifocode_peer_link)
    find_package(Qt6 REQUIRED COMPONENTS Core)
    set(_faifocode_transport "${CMAKE_CURRENT_LIST_DIR}/../apps/daemon/src/transport")
    add_library(faifocode_peer_link STATIC
        "${_faifocode_transport}/FrameCodec.cpp" "${_faifocode_transport}/FrameCodec.h"
        "${_faifocode_transport}/PeerLink.h"
        "${_faifocode_transport}/SelectedPath.h"
        "${_faifocode_transport}/SendQueue.h"
        "${_faifocode_transport}/WebRtcPeerLink.cpp" "${_faifocode_transport}/WebRtcPeerLink.h")
    set_target_properties(faifocode_peer_link PROPERTIES AUTOMOC ON)
    target_include_directories(faifocode_peer_link PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/../apps/daemon/src>")
    target_link_libraries(faifocode_peer_link PUBLIC Qt6::Core LibDataChannel::LibDataChannelStatic)
    if(COMMAND faifocode_enable_warnings)
        faifocode_enable_warnings(faifocode_peer_link)
    endif()
    unset(_faifocode_transport)
endif()
