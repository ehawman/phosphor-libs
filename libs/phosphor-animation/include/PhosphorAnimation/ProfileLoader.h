// SPDX-FileCopyrightText: 2026 fuddlesworth
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <PhosphorAnimation/CurveLoader.h> // LiveReload re-export
#include <PhosphorAnimation/phosphoranimation_export.h>

#include <PhosphorFsLoader/DirectoryLoader.h>
#include <PhosphorFsLoader/IDirectoryLoaderSink.h>

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <memory>

namespace PhosphorAnimation {

class CurveRegistry;
class PhosphorProfileRegistry;

/// Scans JSON profile-definition files and registers them with PhosphorProfileRegistry.
/// Shaped like CurveLoader, diverging in two places: an owner-tag constructor
/// parameter, and a synchronous `rescanNow()` for the consumer that writes profile
/// files and reads the registry back in the same call. Nothing needs the second of
/// curves, so CurveLoader has no twin for it.
///
/// There is deliberately no membership accessor here. "Is this path tracked by this
/// loader" is almost never the question a consumer means, and answering it is
/// actively misleading: a path can be tracked here while the registry entry for it
/// belongs to somebody else, including an untagged direct publish. Ask
/// `PhosphorProfileRegistry::ownerOf()` instead, which is the ownership question and
/// is equally O(1). The distinction prevents a self-poisoning merge: a consumer
/// that folds its own registered profiles back into the registry this loader
/// owns would see them wiped on the next rescan, because the loader clears its
/// OWN tag wholesale. Ownership, not tracking, is what tells the two apart.
/// User curves must already be registered (CurveLoader first).
/// Profiles loaded here are preset templates — settings UIs deep-copy into active profiles.
class PHOSPHORANIMATION_EXPORT ProfileLoader : public QObject
{
    Q_OBJECT

public:
    /// If @p ownerTag is empty, a unique per-instance tag is generated.
    /// A NON-empty tag must be unique per process against the same registry:
    /// two loaders sharing one tag each `reloadFromOwner` their own partition
    /// on every rescan and each `clearOwner` in their destructor, so they
    /// mutually wipe each other's entries. (Every in-tree tag is a distinct
    /// constant.)
    explicit ProfileLoader(PhosphorProfileRegistry& registry, CurveRegistry& curveRegistry,
                           const QString& ownerTag = {}, QObject* parent = nullptr);
    ~ProfileLoader() override;

    int loadFromDirectory(const QString& directory, LiveReload liveReload = LiveReload::Off);

    /// Scan multiple directories in caller-declared priority order.
    int loadFromDirectories(
        const QStringList& directories, LiveReload liveReload = LiveReload::Off,
        PhosphorFsLoader::RegistrationOrder order = PhosphorFsLoader::RegistrationOrder::LowestPriorityFirst);

    int loadLibraryBuiltins(LiveReload liveReload = LiveReload::Off);

    QString ownerTag() const;
    void requestRescan();
    /// Rescan synchronously, so a caller that just wrote or deleted a
    /// profile file can read the registry back in the same call. The
    /// debounced `requestRescan` would answer that read with the
    /// pre-write state.
    void rescanNow();
    int registeredCount() const;

    struct Entry
    {
        QString path;
        QString sourcePath;
        QString systemSourcePath;
    };
    QList<Entry> entries() const;

Q_SIGNALS:
    void profilesChanged();

private:
    class Sink;
    std::unique_ptr<Sink> m_sink;
    std::unique_ptr<PhosphorFsLoader::DirectoryLoader> m_loader;
    /// Set at the top of the destructor; gates the public rescan entry
    /// points so a re-entrant call delivered during teardown no-ops instead
    /// of re-registering the entries clearOwner just removed.
    bool m_destroying = false;
};

} // namespace PhosphorAnimation
