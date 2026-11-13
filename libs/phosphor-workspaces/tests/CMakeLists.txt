# SPDX-FileCopyrightText: 2026 fuddlesworth
# SPDX-License-Identifier: LGPL-2.1-or-later

# PhosphorWorkspaces unit tests. Headless — the WorkspaceMap is a pure value
# type and the WorkspaceReconciler's inputs are plain calls (no D-Bus), so the
# suites drive scripted notification sequences directly. GUILESS (the
# reconciler's ledger expiry and destroy debounce need an event dispatcher).

find_package(Qt6 REQUIRED COMPONENTS Test)

# The workspace-map, reconciler, ledger and VirtualDesktopManager suites.
# Headless: the WorkspaceMap is a pure value type, and the WorkspaceReconciler's
# and the manager's inputs are plain calls (no bus traffic, no KWin; the
# manager's suite builds D-Bus messages but never sends one), so the suites
# drive scripted notification sequences directly. The reconciler's ledger
# expiry and destroy debounce run on timers, so those suites need a running
# event loop, which a QCoreApplication supplies without a platform plugin.
# Every suite uses QTEST_GUILESS_MAIN, and nothing here links Qt6::Gui.
function(pw_add_test _name)
    add_executable(${_name} ${ARGN})
    set_target_properties(${_name} PROPERTIES AUTOMOC ON)
    target_compile_features(${_name} PRIVATE cxx_std_20)
    target_link_libraries(${_name}
        PRIVATE
            Qt6::Test
            Qt6::Core
            PhosphorWorkspaces::PhosphorWorkspaces
    )
    add_test(NAME ${_name} COMMAND ${_name})
    phosphor_apply_test_isolation(${_name})
    set_tests_properties(${_name} PROPERTIES LABELS "phosphorworkspaces")
endfunction()

pw_add_test(pw_test_workspace_map test_workspace_map.cpp)
pw_add_test(pw_test_workspace_reconciler test_workspace_reconciler.cpp)
pw_add_test(pw_test_workspace_ledger test_workspace_ledger.cpp)
pw_add_test(pw_test_virtualdesktopmanager test_virtualdesktopmanager.cpp)
# Qt6::DBus on top of the shared set: the suite hands the manager's KWin signal
# slots whole D-Bus messages, malformed ones included, to cover the parsing the
# protected ingest seams sit behind.
target_link_libraries(pw_test_virtualdesktopmanager PRIVATE Qt6::DBus)

# The ActivityManager suite drives the manager against a fake activity service,
# so it has nothing to test in a build without the activities library.
if(TARGET Plasma::Activities OR TARGET KF6::Activities)
    # The private bus matters more here than for most suites: the test registers a
    # fake org.kde.ActivityManager, and on the ambient session bus it would either
    # meet the real kactivitymanagerd (the test then skips) or stand in for it in
    # the developer's own session. Qt6::DBus on top of the shared set, because the
    # fake service is a QDBus object the test registers itself.
    pw_add_test(pw_test_activitymanager test_activitymanager.cpp)
    target_link_libraries(pw_test_activitymanager PRIVATE Qt6::DBus)
endif()
