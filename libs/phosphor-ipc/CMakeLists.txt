# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# PhosphorIpc, typed JSON-over-Unix-socket invocation channel for Phosphor
# applications such as phosphor-shell. Lets compositor keybinds, external scripts, and other
# shells drive Phosphor actions via `phosphorctl call <target>.<fn>`,
# without replacing the existing D-Bus surface. It holds the router of an
# application (IpcRouter) and the QML type for its targets (IpcTarget). It
# also holds a client of the wire format for C++ programs (IpcClient).

cmake_minimum_required(VERSION 3.16)

set(PHOSPHORIPC_VERSION "0.5.0")

# The Qt floor this library requires AND advertises in its generated
# PhosphorIpcConfig.cmake. Taken from the top-level QT_MIN_VERSION when built in-tree so
# the two cannot drift, with its own value for a STANDALONE build, where that
# variable does not exist. The fallback is not optional: the Config template
# substitutes this, and an undefined variable expands to nothing and ships a config
# whose find_dependency(Qt6 ...) carries no version floor at all.
if(DEFINED QT_MIN_VERSION)
    set(PHOSPHORIPC_QT_MIN ${QT_MIN_VERSION})
else()
    set(PHOSPHORIPC_QT_MIN "6.10.0")
endif()
# Wire-protocol version. Build-time invariant only: there is no
# on-wire handshake and no version-negotiation message in the
# protocol. The constant is exported as PHOSPHOR_IPC_PROTOCOL_VERSION
# so the static_assert in IpcProtocol.h can cross-check this CMake
# value against the header constant at compile time. Bumped whenever
# the JSON shape on the wire changes incompatibly.
set(PHOSPHOR_IPC_PROTOCOL_VERSION 1)

if(NOT PROJECT_VERSION)
    project(PhosphorIpc VERSION ${PHOSPHORIPC_VERSION} LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    # Stay strictly ISO C++20, no GNU extensions in LGPL public headers.
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_AUTOMOC ON)
endif()

include(GenerateExportHeader)

# ═══════════════════════════════════════════════════════════════════════════════
# Dependencies
# ═══════════════════════════════════════════════════════════════════════════════

# Core: QObject / QVariant / QString. Network: QLocalServer /
# QLocalSocket, which the public headers only name. The link is public all
# the same. A program that uses a socket of its own gets QtNetwork with
# the library, as this library's tests do.
# Qml: IpcTarget's QML_ELEMENT registration, and the JavaScript values
# (QJSValue) that variantToJson turns into JSON. No Gui here: none of the
# public headers (IpcRouter, IpcTarget, IpcClient, IpcProtocol,
# IpcSchemaGenerator, IpcEngine, IpcCallContext, IpcPendingReply, the
# PhosphorIpc umbrella) pull in any QtGui types, so linking
# Gui at the core target would force CLI consumers like phosphorctl
# to drag in the full GUI stack for no reason. Keeping the find_package
# list aligned with PhosphorIpcConfig.cmake.in's downstream find_dependency
# block so the build-side dependency set doesn't drift from the
# install-side one.
find_package(Qt6 ${PHOSPHORIPC_QT_MIN} REQUIRED COMPONENTS Core Qml Network)

# Qt 6.5+ resource-prefix policy. NEW = use `:/qt/qml/` as the QML
# module resource prefix. Without this, qt_add_qml_module emits
# QTP0001 dev warnings on every configure.
if(COMMAND qt_policy)
    qt_policy(SET QTP0001 NEW)
endif()

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ═══════════════════════════════════════════════════════════════════════════════
# Library
# ═══════════════════════════════════════════════════════════════════════════════

set(phosphoripc_public_HDRS
    include/PhosphorIpc/PhosphorIpc.h
    include/PhosphorIpc/IpcCallContext.h
    include/PhosphorIpc/IpcClient.h
    include/PhosphorIpc/IpcPendingReply.h
    include/PhosphorIpc/IpcRouter.h
    include/PhosphorIpc/IpcTarget.h
    include/PhosphorIpc/IpcEngine.h
    include/PhosphorIpc/IpcProtocol.h
    include/PhosphorIpc/IpcSchemaGenerator.h
)

set(phosphoripc_SRCS
    src/ipccallcontext.cpp
    src/ipcclient.cpp
    src/ipcpendingreply.cpp
    src/ipcrouter.cpp
    src/ipcrouterdispatch.cpp
    src/ipctarget.cpp
    src/ipcengine.cpp
    src/ipcprotocol.cpp
    src/ipcschemagenerator.cpp
)

add_library(PhosphorIpc SHARED
    ${phosphoripc_public_HDRS}
    ${phosphoripc_SRCS}
)

add_library(PhosphorIpc::PhosphorIpc ALIAS PhosphorIpc)

generate_export_header(PhosphorIpc
    EXPORT_FILE_NAME ${CMAKE_CURRENT_BINARY_DIR}/PhosphorIpc/phosphoripc_export.h
    EXPORT_MACRO_NAME PHOSPHORIPC_EXPORT
)

if(NOT DEFINED KDE_INSTALL_INCLUDEDIR)
    include(GNUInstallDirs)
    set(KDE_INSTALL_INCLUDEDIR ${CMAKE_INSTALL_INCLUDEDIR})
endif()

if(NOT DEFINED KDE_INSTALL_LIBDIR)
    include(GNUInstallDirs)
    set(KDE_INSTALL_LIBDIR ${CMAKE_INSTALL_LIBDIR})
endif()

target_include_directories(PhosphorIpc
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
        $<INSTALL_INTERFACE:${KDE_INSTALL_INCLUDEDIR}>
)

target_compile_features(PhosphorIpc PUBLIC cxx_std_20)

target_compile_definitions(PhosphorIpc
    PUBLIC
        PHOSPHOR_IPC_PROTOCOL_VERSION=${PHOSPHOR_IPC_PROTOCOL_VERSION}
)

target_link_libraries(PhosphorIpc
    PUBLIC
        Qt6::Core
        Qt6::Qml
        Qt6::Network
)

set_target_properties(PhosphorIpc PROPERTIES
    VERSION ${PHOSPHORIPC_VERSION}
    SOVERSION 0
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    UNITY_BUILD OFF
)

# ═══════════════════════════════════════════════════════════════════════════════
# Command-line client
# ═══════════════════════════════════════════════════════════════════════════════
#
# PhosphorIpcCli is the command-line client of a socket (call, list, schema,
# subscribe) as a library. Each app has a small program of its own
# (lambentctl, phosphorctl) that names its socket and calls
# PhosphorIpcCli::run(). It needs QtCore and QtNetwork only, but links
# PhosphorIpc for the wire format and the socket names.

set(phosphoripccli_public_HDRS
    include/PhosphorIpcCli/PhosphorIpcCli.h
)

add_library(PhosphorIpcCli SHARED
    ${phosphoripccli_public_HDRS}
    src/cli/client.cpp
    src/cli/client.h
    src/cli/run.cpp
    src/cli/subcommand_call.cpp
    src/cli/subcommand_list.cpp
    src/cli/subcommand_schema.cpp
    src/cli/subcommand_subscribe.cpp
    src/cli/subcommands.h
    src/cli/subcommands_common.cpp
)

add_library(PhosphorIpc::PhosphorIpcCli ALIAS PhosphorIpcCli)

generate_export_header(PhosphorIpcCli
    EXPORT_FILE_NAME ${CMAKE_CURRENT_BINARY_DIR}/PhosphorIpcCli/phosphoripccli_export.h
    EXPORT_MACRO_NAME PHOSPHORIPCCLI_EXPORT
)

target_include_directories(PhosphorIpcCli
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
        $<INSTALL_INTERFACE:${KDE_INSTALL_INCLUDEDIR}>
)

target_compile_features(PhosphorIpcCli PUBLIC cxx_std_20)

target_link_libraries(PhosphorIpcCli
    PUBLIC
        Qt6::Core
    PRIVATE
        PhosphorIpc::PhosphorIpc
        Qt6::Network
)

set_target_properties(PhosphorIpcCli PROPERTIES
    VERSION ${PHOSPHORIPC_VERSION}
    SOVERSION 0
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    UNITY_BUILD OFF
)

# ═══════════════════════════════════════════════════════════════════════════════
# QML module registrar
# ═══════════════════════════════════════════════════════════════════════════════
#
# IpcTarget is declared with QML_ELEMENT in the SHARED PhosphorIpc
# library. A separate STATIC qt_add_qml_module call publishes the
# "Phosphor.Ipc" import URI by generating the QML module registrar
# and the plugin glue. Consumers link both PhosphorIpc::PhosphorIpcQml
# (the namespaced alias declared below) and the unnamespaced
# PhosphorIpcQmlplugin target that qt_add_qml_module creates to get
# the type registered in their QQmlEngine. Mirrors the PhosphorTheme
# / PhosphorThemeQml split. Both are installed and exported too
# (phosphor_install_static_qml_module below), for a program that links
# an installed phosphor-libs.
#
# The module needs QtQml only. Its generated registration code names no
# QtGui type, and tests/test_phosphor_ipc_qmlmodule.cpp loads it under a
# QCoreApplication.

# Directory-scope suppression of -Wmissing-include-dirs for the targets
# qt_add_qml_module generates here: Qt adds <target>_autogen/include to each
# sub-target's -I list, but when a module carries no Q_OBJECT sources AUTOMOC
# never creates that directory (and --clean-first deletes it), so cc1plus
# warns on a Qt-managed scratch path.
set_property(DIRECTORY APPEND PROPERTY COMPILE_OPTIONS "-Wno-missing-include-dirs")

qt_add_qml_module(PhosphorIpcQml
    URI Phosphor.Ipc
    VERSION 1.0
    STATIC
    OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/qml/Phosphor/Ipc
)
# The module registers IpcTarget as a foreign type, so the type and its
# meta-object stay in libPhosphorIpc alone. With IpcTarget.h as a source
# of the module, moc would compile the meta-object a second time into the
# static library. A program would then hold two definitions of it.
qt_generate_foreign_qml_types(PhosphorIpc PhosphorIpcQml)

add_library(PhosphorIpc::PhosphorIpcQml ALIAS PhosphorIpcQml)

# The generated header of the foreign types,
# PhosphorIpc_PhosphorIpcQml.h, has #include <IpcTarget.h>
# (bare basename of the header). Adding the PhosphorIpc/
# directory itself to the include path lets that bare include
# resolve without changing the public header layout.
target_include_directories(PhosphorIpcQml
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include/PhosphorIpc
)

target_link_libraries(PhosphorIpcQml
    PUBLIC
        PhosphorIpc::PhosphorIpc
        Qt6::Core
        Qt6::Qml
)

target_compile_features(PhosphorIpcQml PUBLIC cxx_std_20)

set_target_properties(PhosphorIpcQml PROPERTIES
    UNITY_BUILD OFF
)

# ═══════════════════════════════════════════════════════════════════════════════
# Install
# ═══════════════════════════════════════════════════════════════════════════════

if(NOT DEFINED KDE_INSTALL_BINDIR)
    include(GNUInstallDirs)
    set(KDE_INSTALL_BINDIR ${CMAKE_INSTALL_BINDIR})
endif()

if(NOT COMMAND phosphor_install_targets)
    include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/PhosphorSuite.cmake")
endif()
phosphor_install_targets(TARGETS PhosphorIpc EXPORT PhosphorIpcTargets)
phosphor_install_targets(TARGETS PhosphorIpcCli EXPORT PhosphorIpcTargets)
phosphor_install_static_qml_module(PhosphorIpcQml EXPORT PhosphorIpcTargets)

phosphor_install_devel(FILES ${phosphoripc_public_HDRS}
    DESTINATION ${KDE_INSTALL_INCLUDEDIR}/PhosphorIpc
)
phosphor_install_devel(FILES ${CMAKE_CURRENT_BINARY_DIR}/PhosphorIpc/phosphoripc_export.h
    DESTINATION ${KDE_INSTALL_INCLUDEDIR}/PhosphorIpc
)
phosphor_install_devel(FILES ${phosphoripccli_public_HDRS}
        ${CMAKE_CURRENT_BINARY_DIR}/PhosphorIpcCli/phosphoripccli_export.h
    DESTINATION ${KDE_INSTALL_INCLUDEDIR}/PhosphorIpcCli
)

phosphor_install_devel(EXPORT PhosphorIpcTargets
    FILE PhosphorIpcTargets.cmake
    NAMESPACE PhosphorIpc::
    DESTINATION ${KDE_INSTALL_LIBDIR}/cmake/PhosphorIpc
)

include(CMakePackageConfigHelpers)
phosphor_static_qml_import_dir(PHOSPHOR_STATIC_QML_IMPORT_DIR)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/PhosphorIpcConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/PhosphorIpcConfig.cmake"
    INSTALL_DESTINATION ${KDE_INSTALL_LIBDIR}/cmake/PhosphorIpc
    PATH_VARS PHOSPHOR_STATIC_QML_IMPORT_DIR
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/PhosphorIpcConfigVersion.cmake"
    VERSION ${PHOSPHORIPC_VERSION}
    COMPATIBILITY SameMajorVersion
)
phosphor_install_devel(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/PhosphorIpcConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/PhosphorIpcConfigVersion.cmake"
    DESTINATION ${KDE_INSTALL_LIBDIR}/cmake/PhosphorIpc
)

# ═══════════════════════════════════════════════════════════════════════════════
# Tests
# ═══════════════════════════════════════════════════════════════════════════════

if(CMAKE_PROJECT_NAME STREQUAL "PhosphorIpc" OR PHOSPHOR_LIBS_TESTS)
    enable_testing()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
        add_subdirectory(tests)
    endif()
endif()
