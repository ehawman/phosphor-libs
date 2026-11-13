# SPDX-FileCopyrightText: 2026 fuddlesworth
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# PhosphorWorkspaces — Virtual desktop / workspace management.

cmake_minimum_required(VERSION 3.16)

# 0.2.0: WorkspaceMap and WorkspaceReconciler joined the public API and
# VirtualDesktopManager's interface changed. SOVERSION stays 0 below, like the
# rest of the phosphor-* catalog, until a deliberate ABI break.
set(PHOSPHORWORKSPACES_VERSION "0.2.0")

# The Qt floor this library requires AND advertises in its generated
# PhosphorWorkspacesConfig.cmake. Taken from the top-level QT_MIN_VERSION when built in-tree so
# the two cannot drift, with its own value for a STANDALONE build, where that
# variable does not exist. The fallback is not optional: the Config template
# substitutes this, and an undefined variable expands to nothing and ships a config
# whose find_dependency(Qt6 ...) carries no version floor at all.
if(DEFINED QT_MIN_VERSION)
    set(PHOSPHORWORKSPACES_QT_MIN ${QT_MIN_VERSION})
else()
    set(PHOSPHORWORKSPACES_QT_MIN "6.10.0")
endif()

if(NOT PROJECT_VERSION)
    project(PhosphorWorkspaces VERSION ${PHOSPHORWORKSPACES_VERSION} LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
endif()

include(GenerateExportHeader)

# Unconditional, like phosphor-zones: in-tree this re-find is a cache hit,
# and a standalone configure has no other source for the Qt targets the
# library links below.
find_package(Qt6 ${PHOSPHORWORKSPACES_QT_MIN} REQUIRED COMPONENTS Core DBus)

set(CMAKE_AUTOMOC ON)

# ═══════════════════════════════════════════════════════════════════════════════
# Dependencies
# ═══════════════════════════════════════════════════════════════════════════════
#
# Found via add_subdirectory in the in-tree build; the guarded find_package
# arms are what make a standalone configure of this directory work.

find_package(Qt6 6.6 REQUIRED COMPONENTS Core DBus)

# PhosphorEngine supplies IVirtualDesktopManager, which VirtualDesktopManager
# implements and its public header includes. PUBLIC — the type is part of this
# library's own API surface.
if(NOT TARGET PhosphorEngine::PhosphorEngine)
    find_package(PhosphorEngine CONFIG REQUIRED)
endif()

# PhosphorIdentity supplies VirtualScreenId, used to resolve a virtual screen
# id back to its parent output. PRIVATE — the include lives in the .cpp.
if(NOT TARGET PhosphorIdentity::PhosphorIdentity)
    find_package(PhosphorIdentity CONFIG REQUIRED)
endif()

add_library(PhosphorWorkspaces SHARED
    include/PhosphorWorkspaces/VirtualDesktopManager.h
    include/PhosphorWorkspaces/ActivityManager.h
    include/PhosphorWorkspaces/WorkspaceMap.h
    include/PhosphorWorkspaces/WorkspaceReconciler.h
    src/VirtualDesktopManager.cpp
    src/ActivityManager.cpp
    src/WorkspaceMap.cpp
    src/WorkspaceReconciler.cpp
    src/WorkspaceReconcilerNamed.cpp
    src/WorkspaceReconcilerScreens.cpp
)
add_library(PhosphorWorkspaces::PhosphorWorkspaces ALIAS PhosphorWorkspaces)

generate_export_header(PhosphorWorkspaces
    EXPORT_FILE_NAME phosphorworkspaces_export.h
    EXPORT_MACRO_NAME PHOSPHORWORKSPACES_EXPORT
)

# Resolve KDE_INSTALL_INCLUDEDIR before target_include_directories expands it
# into $<INSTALL_INTERFACE:>. Until it was set here, a non-KDE configure
# exported no install include directory while the headers still went to
# GNUInstallDirs' includedir.
if(NOT DEFINED KDE_INSTALL_INCLUDEDIR)
    include(GNUInstallDirs)
    set(KDE_INSTALL_INCLUDEDIR ${CMAKE_INSTALL_INCLUDEDIR})
endif()

target_include_directories(PhosphorWorkspaces
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
        $<INSTALL_INTERFACE:${KDE_INSTALL_INCLUDEDIR}>
)

target_compile_features(PhosphorWorkspaces PUBLIC cxx_std_20)

target_link_libraries(PhosphorWorkspaces
    PUBLIC
        Qt6::Core
        PhosphorEngine::PhosphorEngine
    PRIVATE
        Qt6::DBus
        PhosphorIdentity::PhosphorIdentity
)

# Optional activities support — PlasmaActivities is the canonical KDE
# Plasma 6 package; KF6Activities is the older KF6 name still shipped on
# some 6.x distros. KF5 KActivities is intentionally not consulted —
# Plasma 6 dropped KF5 entirely.
find_package(PlasmaActivities QUIET)
if(NOT PlasmaActivities_FOUND)
    find_package(KF6Activities QUIET)
endif()

# Gate the compile-define on the actual IMPORTED target existing, not
# on _FOUND. A legacy Config that exposes only variables (no target)
# would otherwise wire `HAVE_KACTIVITIES` without a link dependency,
# producing undefined-symbol errors in the daemon's ActivityManager.
# This is the only activities lookup in the tree: the app tier links nothing
# from it directly, and it runs whatever USE_KDE_FRAMEWORKS says, since the
# library knows no app-tier option.
if(TARGET Plasma::Activities)
    target_compile_definitions(PhosphorWorkspaces PRIVATE HAVE_KACTIVITIES)
    target_link_libraries(PhosphorWorkspaces PRIVATE Plasma::Activities)
    message(STATUS "PhosphorWorkspaces: PlasmaActivities found, activity support enabled")
elseif(TARGET KF6::Activities)
    target_compile_definitions(PhosphorWorkspaces PRIVATE HAVE_KACTIVITIES)
    target_link_libraries(PhosphorWorkspaces PRIVATE KF6::Activities)
    message(STATUS "PhosphorWorkspaces: KF6Activities found, activity support enabled")
else()
    message(STATUS "PhosphorWorkspaces: no activities library found, activity support disabled")
endif()

if(CMAKE_PROJECT_NAME STREQUAL "PhosphorWorkspaces" OR BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()

# ═══════════════════════════════════════════════════════════════════════════════
# Install
# ═══════════════════════════════════════════════════════════════════════════════

if(NOT DEFINED KDE_INSTALL_LIBDIR)
    include(GNUInstallDirs)
    set(KDE_INSTALL_LIBDIR ${CMAKE_INSTALL_LIBDIR})
endif()

if(NOT DEFINED KDE_INSTALL_BINDIR)
    include(GNUInstallDirs)
    set(KDE_INSTALL_BINDIR ${CMAKE_INSTALL_BINDIR})
endif()

set_target_properties(PhosphorWorkspaces PROPERTIES
    VERSION ${PHOSPHORWORKSPACES_VERSION}
    SOVERSION 0
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

install(TARGETS PhosphorWorkspaces
    EXPORT PhosphorWorkspacesTargets
    LIBRARY DESTINATION ${KDE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${KDE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${KDE_INSTALL_BINDIR}
)

install(DIRECTORY include/PhosphorWorkspaces
    DESTINATION ${KDE_INSTALL_INCLUDEDIR}
)

install(FILES "${CMAKE_CURRENT_BINARY_DIR}/phosphorworkspaces_export.h"
    DESTINATION ${KDE_INSTALL_INCLUDEDIR}/PhosphorWorkspaces
)

install(EXPORT PhosphorWorkspacesTargets
    FILE PhosphorWorkspacesTargets.cmake
    NAMESPACE PhosphorWorkspaces::
    DESTINATION ${KDE_INSTALL_LIBDIR}/cmake/PhosphorWorkspaces
)

include(CMakePackageConfigHelpers)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/PhosphorWorkspacesConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/PhosphorWorkspacesConfig.cmake"
    INSTALL_DESTINATION ${KDE_INSTALL_LIBDIR}/cmake/PhosphorWorkspaces
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/PhosphorWorkspacesConfigVersion.cmake"
    VERSION ${PHOSPHORWORKSPACES_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/PhosphorWorkspacesConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/PhosphorWorkspacesConfigVersion.cmake"
    DESTINATION ${KDE_INSTALL_LIBDIR}/cmake/PhosphorWorkspaces
)

# The workspace-map, reconciler, ledger and VirtualDesktopManager suites need
# nothing beyond Qt, so the tree is entered unconditionally. The ActivityManager
# suite inside it gates itself on the activities library.
if(CMAKE_PROJECT_NAME STREQUAL "PhosphorWorkspaces" OR BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()
