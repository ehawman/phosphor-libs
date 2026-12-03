// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

// One type of each static module. main.cpp creates it.
import QtQuick
import Phosphor.Ipc
import org.phosphor.animation
import org.phosphor.control
import org.phosphor.surface

Item {
    property PhosphorMotionAnimation motion: PhosphorMotionAnimation {}
    property IpcTarget ipcTarget: IpcTarget {}
    property SidebarRows sidebarRows: SidebarRows {}

    SurfaceShaderItem {}
}
