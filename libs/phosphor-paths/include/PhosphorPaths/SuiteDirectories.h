// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <PhosphorPaths/phosphorpaths_export.h>

#include <QString>

namespace PhosphorPaths {

/// Every Phosphor app's files live under one folder, `phosphor-works`, in each
/// XDG root. What the apps share sits in common trees directly beneath it
/// (`phosphor-works/layouts`, `phosphor-works/shaders/<family>`, ...); what
/// belongs to one app sits in that app's own folder (`phosphor-works/<app>`):
/// its config files, state, cache and the data only it reads.

/// The folder every Phosphor app's files live under, in each XDG root.
PHOSPHORPATHS_EXPORT QString suiteDirectoryName();

/// A tree every Phosphor app shares, relative to the XDG data roots:
/// `phosphor-works/<tree>`, the form QStandardPaths::locate takes.
PHOSPHORPATHS_EXPORT QString commonDataSubdir(const QString& tree);

/// Whether @p name is one directory name that cannot leave the folder it is
/// joined to: not empty or only whitespace, not `.` or `..`, and with no
/// slash, backslash or control character.
PHOSPHORPATHS_EXPORT bool isValidDirectoryName(const QString& name);

/// The application's own folder name inside `phosphor-works` (PlasmaZones:
/// `plasmazones`). Set once, at the top of main(), before anything reads a
/// path. Nothing here supplies a default: reading it unset is a programming
/// error and aborts, rather than handing out a path every app shares. A name
/// that isValidDirectoryName() refuses aborts too.
PHOSPHORPATHS_EXPORT void setAppDirectoryName(const QString& name);
PHOSPHORPATHS_EXPORT QString appDirectoryName();

/// The application's own folder relative to an XDG root:
/// `phosphor-works/<app>`. Under the data roots, the form
/// QStandardPaths::locate takes for data only this app reads.
PHOSPHORPATHS_EXPORT QString appSubdir();

/// The application's writable config, data, state and cache directories:
/// `phosphor-works/<app>` under the generic config, data, state and cache
/// locations. One per app, whichever of its executables asks.
PHOSPHORPATHS_EXPORT QString appConfigDir();
PHOSPHORPATHS_EXPORT QString appDataDir();
PHOSPHORPATHS_EXPORT QString appStateDir();
PHOSPHORPATHS_EXPORT QString appCacheDir();

/// The package library of the application: the packages that it knows of
/// and loads only when the user turns them on. Relative to the XDG data
/// roots, `phosphor-works/<app>/packages`, the form QStandardPaths::locateAll
/// takes: the app's install puts its bundled packages there, and the user's
/// installed packages are in the writable one.
PHOSPHORPATHS_EXPORT QString appPackagesSubdir();
/// The writable package library: `appDataDir()/packages`.
PHOSPHORPATHS_EXPORT QString appPackagesDir();
/// The lock file of the packages that the user installed, which only the
/// package installer writes: `packages.lock.json` in appConfigDir(), beside
/// the config file.
PHOSPHORPATHS_EXPORT QString appPackagesLockFile();

} // namespace PhosphorPaths
