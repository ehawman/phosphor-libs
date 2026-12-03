# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# cmake -P script of the test phosphor_libs_static_qml_install (CMakeLists.txt
# beside it gives the variables). It fails at the first step that fails.

function(run_step name)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${name} failed (${result}):\n${output}")
    endif()
    message(STATUS "${name}: done")
    set(step_output "${output}" PARENT_SCOPE)
endfunction()

set(destdir "${PHOSPHOR_WORK_DIR}/destdir")
set(prefix "${destdir}${PHOSPHOR_INSTALL_PREFIX}")
set(consumer_build "${PHOSPHOR_WORK_DIR}/consumer-build")
file(REMOVE_RECURSE "${PHOSPHOR_WORK_DIR}")

# 1. Install this build. DESTDIR, because the Qt plugin and QML directories can
#    be absolute.
set(ENV{DESTDIR} "${destdir}")
run_step("install" ${CMAKE_COMMAND} --install "${PHOSPHOR_BUILD_DIR}")
unset(ENV{DESTDIR})

# 2. Configure and build the consumer against the installed tree only. The
#    package registry stays out, and consumer/CMakeLists.txt checks that each
#    package came from the DESTDIR. A warning that names a plugin of this tree
#    fails the step: that is how qt_import_qml_plugins() reports a plugin that
#    it cannot link. It also warns about the SHARED plugins of the modules that
#    the QML of org.phosphor.control imports (Kirigami), which a program loads
#    at run time.
run_step("configure the consumer" ${CMAKE_COMMAND}
    -S "${PHOSPHOR_CONSUMER_DIR}" -B "${consumer_build}"
    -G "${PHOSPHOR_GENERATOR}"
    "-DCMAKE_MAKE_PROGRAM=${PHOSPHOR_MAKE_PROGRAM}"
    "-DCMAKE_CXX_COMPILER=${PHOSPHOR_CXX_COMPILER}"
    "-DCMAKE_CXX_FLAGS=${PHOSPHOR_CXX_FLAGS}"
    "-DCMAKE_BUILD_TYPE=${PHOSPHOR_BUILD_TYPE}"
    "-DCMAKE_PREFIX_PATH=${prefix}"
    "-DPHOSPHOR_EXPECTED_PREFIX=${prefix}"
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF)
if(step_output MATCHES "link target it defines[ \n]*\\(Phosphor[A-Za-z]*Qmlplugin\\)")
    message(FATAL_ERROR "configure the consumer warned:\n${step_output}")
endif()
run_step("build the consumer" ${CMAKE_COMMAND} --build "${consumer_build}")

# 3. Run both programs. No display, and no session bus: nothing here may reach
#    the user's session.
set(ENV{QT_QPA_PLATFORM} "offscreen")
set(ENV{DBUS_SESSION_BUS_ADDRESS} "unix:path=${PHOSPHOR_WORK_DIR}/no-bus")
unset(ENV{QML_IMPORT_PATH})
unset(ENV{QML2_IMPORT_PATH})
foreach(program IN ITEMS static_qml_direct_link static_qml_import_scan)
    run_step("run ${program}" "${consumer_build}/${program}")
    message(STATUS "${step_output}")
endforeach()

# The installed tree is large: keep it only when a step failed.
file(REMOVE_RECURSE "${PHOSPHOR_WORK_DIR}")
