# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# A program outside the tree that uses the STATIC QML modules of an installed
# phosphor-libs. ../RunInstallTest.cmake configures it against a DESTDIR.

cmake_minimum_required(VERSION 3.23)
project(PhosphorStaticQmlConsumer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
# PhosphorAnimation links Qt's QuickPrivate, which warns about it.
set(QT_NO_PRIVATE_MODULE_WARNING ON)

find_package(Qt6 6.10 REQUIRED COMPONENTS Core Gui Qml Quick)

set(_packages PhosphorAnimation PhosphorIpc PhosphorSurfaceQuick PhosphorControl)
foreach(_package IN LISTS _packages)
    find_package(${_package} CONFIG REQUIRED)
    # The packages must come from the installed tree under test.
    cmake_path(IS_PREFIX PHOSPHOR_EXPECTED_PREFIX "${${_package}_DIR}" NORMALIZE _from_prefix)
    if(NOT _from_prefix)
        message(FATAL_ERROR "${_package} came from ${${_package}_DIR}, not from ${PHOSPHOR_EXPECTED_PREFIX}")
    endif()
endforeach()

set(_modules
    PhosphorAnimation::PhosphorAnimationQml
    PhosphorIpc::PhosphorIpcQml
    PhosphorSurfaceQuick::PhosphorSurfaceQuickQml
    PhosphorControl::PhosphorControlQml
)

# Links each module and its plugin by name, as the apps do.
add_executable(static_qml_direct_link main.cpp)
target_link_libraries(static_qml_direct_link PRIVATE
    Qt6::Quick
    ${_modules}
    PhosphorAnimationQmlplugin
    PhosphorIpcQmlplugin
    PhosphorSurfaceQuickQmlplugin
    PhosphorControlQmlplugin
)

# Links the modules only. qt_import_qml_plugins() finds the imports of
# main.qml, reads the installed qmldir of each module and links its plugin.
add_executable(static_qml_import_scan main.cpp)
target_link_libraries(static_qml_import_scan PRIVATE Qt6::Quick ${_modules})
set_target_properties(static_qml_import_scan PROPERTIES
    QT_QML_IMPORT_PATH "${PhosphorAnimation_STATIC_QML_IMPORT_PATH}"
)
qt_import_qml_plugins(static_qml_import_scan)

foreach(_program static_qml_direct_link static_qml_import_scan)
    target_compile_definitions(${_program} PRIVATE
        "MAIN_QML=\"${CMAKE_CURRENT_SOURCE_DIR}/main.qml\""
    )
endforeach()
