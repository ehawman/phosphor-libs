// SPDX-FileCopyrightText: 2026 fuddlesworth
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "PhosphorControl/FacetHost.h"

#include "PhosphorControl/ApplicationController.h"
#include "PhosphorControl/FacetContext.h"
#include "PhosphorControl/FacetModule.h"
#include "PhosphorControl/PageController.h"
#include "PhosphorControl/PageRegistry.h"
#include "PhosphorControl/SearchController.h"
#include "PhosphorControl/SearchEntry.h"
#include "facetplaceholderpage_p.h"

#include <PhosphorConfig/IBackend.h>

#include <QCollator>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QThread>
#include <QTimeZone>
#include <QVariantMap>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <utility>

namespace PhosphorControl {

namespace {
Q_LOGGING_CATEGORY(lcFacetHost, "phosphorcontrol.facethost")

const QString CategoryPrefix = QStringLiteral("@category/");
const QString DefaultCategory = QStringLiteral("apps");

// The page a module page shows until its module loads, and for good when the
// module cannot load. Navigating to the page loads the module first, so it is
// only ever seen with a reason.
const QUrl UnavailablePageUrl(QStringLiteral("qrc:/qt/qml/org/phosphor/control/qml/FacetUnavailablePage.qml"));

// The file the OS opens for @p path, which FacetContext::configBackend and
// FacetHost::configBackend have checked is absolute: symbolic links followed,
// and `.`, `..` and doubled separators removed. The file and the directories
// above it may not exist yet, so the walk goes one name at a time and keeps
// whatever is missing as written, where QFileInfo::canonicalFilePath gives
// up. The key is therefore the same before the directory exists, once it
// does and once the file does. A `..` leaves the directory a link leads to,
// as it does for the OS, where QDir::cleanPath drops the link's name
// instead. A link whose target is missing is followed too, because writing
// through it creates that target.
QString configFileKey(const QString& path)
{
    // What Linux follows in one lookup. A cycle of links ends here too, with
    // the name it stopped at kept as written.
    constexpr int MaxLinksFollowed = 40;
    const auto namesIn = [](const QString& part) {
        return part.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    };
    QStringList pending = namesIn(path);
    QStringList resolved;
    int linksFollowed = 0;
    while (!pending.isEmpty()) {
        const QString name = pending.takeFirst();
        if (name == QLatin1String(".")) {
            continue;
        }
        if (name == QLatin1String("..")) {
            if (!resolved.isEmpty()) {
                resolved.removeLast();
            }
            continue;
        }
        const QFileInfo entry(QLatin1Char('/') + (resolved + QStringList{name}).join(QLatin1Char('/')));
        const QString target =
            entry.isSymbolicLink() && linksFollowed < MaxLinksFollowed ? entry.readSymLink() : QString();
        if (target.isEmpty()) {
            resolved.append(name);
            continue;
        }
        ++linksFollowed;
        // A relative target starts in the link's own directory, which is
        // what `resolved` holds.
        if (target.startsWith(QLatin1Char('/'))) {
            resolved.clear();
        }
        pending = namesIn(target) + pending;
    }
    return QLatin1Char('/') + resolved.join(QLatin1Char('/'));
}
} // namespace

struct FacetHost::Module
{
    /// As parsed. Where the host puts the module never changes it.
    FacetModuleMetadata metadata;
    /// The metadata as scanned, to notice a module that changed on disk
    /// between start() and its first load.
    QJsonObject rawMetadata;
    ModuleState state = ModuleState::Available;
    QString reason;
    /// Whether a Failed state may be retried (canRetry).
    bool retryable = true;
    /// Counts its transitions, so the code announcing one notices when a slot
    /// of that announcement made another.
    quint64 transitions = 0;
    /// The category the module's node went under, empty when it is nested
    /// under another module.
    QString category;
    /// The module node it is nested under, empty for its category.
    QString nodeParent;
    bool nodeRegistered = false;
    /// False once the catalog stopped offering a module that never loaded.
    /// Its extensions are then inactive, as if it were not installed.
    bool installed = true;
    QStringList boundPages;
    /// Its headless domains.
    QList<QPointer<StagingDomain>> domains;
    QList<ISearchProvider*> searchProviders;
    struct Extension
    {
        QPointer<StagingDomain> domain;
        QUrl qmlSource;
        /// Registered with the controller, which happens once the extension
        /// is active and so has a page to count toward.
        bool registered = false;
    };
    /// The sections it registered while loading, by local extension id.
    QHash<QString, Extension> extensions;
};

struct FacetHost::LoadRecord
{
    QString loading;
    qint64 pid = 0;
    /// processIdentity() of the loading process, so a later process that
    /// reuses its pid is not mistaken for it.
    QString process;
    QStringList disabled;
};

// The config backends modules share. A child of the ApplicationController
// rather than a member of the host, so a backend is still there when the
// controller applies a domain after the host is gone. The host makes it in
// its constructor, which puts it ahead of everything the controller adopts
// from a module later, and QObject deletes its children in the order they
// were added. So the backends go before those controllers and domains do.
class FacetHost::ConfigBackends final : public QObject
{
public:
    explicit ConfigBackends(QObject* parent)
        : QObject(parent)
    {
    }

    // By configFileKey. Shared, not unique: QHash values must be copyable.
    // A PhosphorConfig::JsonBackend writes its unsaved changes when it is
    // destroyed, which IBackend does not promise of other backends.
    QHash<QString, std::shared_ptr<PhosphorConfig::IBackend>> backends;
};

PhosphorRegistry::PluginSeam FacetHost::seam()
{
    return PhosphorRegistry::PluginSeam{QStringLiteral("facet"), QStringLiteral(PhosphorFacetModule_iid),
                                        FacetModuleApiVersion};
}

QString FacetHost::pageId(const QString& moduleId, const QString& localPageId)
{
    return moduleId + QLatin1Char(':') + localPageId;
}

QString FacetHost::categoryNodeId(const QString& categoryId)
{
    return CategoryPrefix + categoryId;
}

QUrl FacetHost::placeholderPageSource()
{
    return QUrl(QStringLiteral("qrc:/qt/qml/org/phosphor/control/qml/FacetModulePage.qml"));
}

FacetHost::FacetHost(ApplicationController* controller, QObject* parent)
    : QObject(parent)
    , m_controller(controller)
    , m_catalog(std::make_unique<PhosphorRegistry::PluginCatalog>(seam()))
{
    if (!m_controller) {
        qFatal("FacetHost: controller must not be null");
    }
    m_configBackends = new ConfigBackends(m_controller);
    // An empty state location would put the record at the filesystem root.
    // No location means no crash memory, said once at start().
    const QString stateDir = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation);
    if (!stateDir.isEmpty()) {
        m_sentinelPath = stateDir + QStringLiteral("/phosphor-works/facet-loading");
    }
}

FacetHost::~FacetHost()
{
    if (!m_controller) {
        return;
    }
    m_controller->clearNavigationHook(this);
    m_controller->clearExtensionProvider(this);
    // The slots on those pages read the now empty provider. The sections'
    // domains stay registered and attached, so what they stage is still
    // applied and still marks its page. The config backends they write
    // through stay too: m_configBackends belongs to the controller.
    const QStringList pages = m_extensionsByPage.keys();
    m_extensionsByPage.clear();
    for (const QString& page : pages) {
        m_controller->notifyExtensionsChanged(page);
    }
}

void FacetHost::setSearchPaths(const QList<PhosphorRegistry::PluginSearchPath>& paths)
{
    if (m_started) {
        qCWarning(lcFacetHost) << "FacetHost: setSearchPaths after start() is ignored";
        return;
    }
    m_catalog->setSearchPaths(paths);
}

void FacetHost::setSentinelPath(const QString& path)
{
    if (m_started) {
        qCWarning(lcFacetHost) << "FacetHost: setSentinelPath after start() is ignored";
        return;
    }
    // Made absolute now, so the record stays where it is when the working
    // directory changes later. Empty stays empty: no crash memory.
    m_sentinelPath = path.isEmpty() ? QString() : QFileInfo(path).absoluteFilePath();
}

void FacetHost::setConfigRedirect(const QString& directory)
{
    if (m_started) {
        qCWarning(lcFacetHost) << "FacetHost: setConfigRedirect after start() is ignored";
        return;
    }
    // Absolute, like the load record's path. Empty stays empty: no redirect.
    const QString absolute = directory.isEmpty() ? QString() : QDir(directory).absolutePath();
    if (!absolute.isEmpty() && QDir(absolute).isRoot()) {
        // Every file would land back where it already is.
        qCWarning(lcFacetHost) << "FacetHost: setConfigRedirect to the filesystem root would redirect nothing, ignored";
        return;
    }
    m_configRedirect = absolute;
}

void FacetHost::setLocale(const QLocale& locale)
{
    if (m_started) {
        qCWarning(lcFacetHost) << "FacetHost: setLocale after start() is ignored";
        return;
    }
    m_locale = locale;
}

void FacetHost::setLiveReload(bool enabled)
{
    if (m_started) {
        qCWarning(lcFacetHost) << "FacetHost: setLiveReload after start() is ignored";
        return;
    }
    m_catalog->setLiveReload(enabled);
}

void FacetHost::setSearchController(SearchController* search)
{
    if (m_started) {
        qCWarning(lcFacetHost) << "FacetHost: setSearchController() after start() is ignored";
        return;
    }
    m_search = search;
}

void FacetHost::start()
{
    if (m_started) {
        qCWarning(lcFacetHost) << "FacetHost: start() called twice";
        return;
    }
    if (!m_controller) {
        qCWarning(lcFacetHost) << "FacetHost: start() called after the ApplicationController was destroyed";
        return;
    }
    m_started = true;
    m_starting = true;
    m_collator = QCollator(m_locale);

    for (const BaseCategory& base : BaseCategories) {
        const QString id = QString::fromLatin1(base.id);
        m_categories.insert(id,
                            FacetCategoryMetadata{id,
                                                  QCoreApplication::translate("PhosphorControl::FacetHost", base.name),
                                                  QString::fromLatin1(base.icon), base.order});
    }

    // A module left in the record's "loading" field was loading when a Facet
    // process ended without finishing it. Unless that process is still
    // running (a second instance mid-load), the module is disabled, and the
    // record keeps it disabled across starts until it is retried.
    if (m_sentinelPath.isEmpty()) {
        qCInfo(lcFacetHost) << "FacetHost: no state directory, so a module that crashes Facet is not remembered";
    } else {
        // A process killed between naming a record write's temporary file and
        // renaming it over the record leaves that file behind. A minute is far
        // longer than a write takes, so a second instance writing right now
        // keeps its file. QTemporaryFile's suffix is six letters or digits,
        // and the match is case-sensitive, so a user's copy such as
        // "facet-loading.v1.bak" is left alone.
        const QFileInfo recordInfo(m_sentinelPath);
        QDir recordDir = recordInfo.absoluteDir();
        const QDateTime cutoff = QDateTime::currentDateTimeUtc().addSecs(-60);
        const QString suffixChar = QStringLiteral("[A-Za-z0-9]");
        const QFileInfoList strays =
            recordDir.entryInfoList({recordInfo.fileName() + QLatin1Char('.') + suffixChar.repeated(6)},
                                    QDir::Files | QDir::Hidden | QDir::System | QDir::CaseSensitive);
        for (const QFileInfo& stray : strays) {
            if (stray.lastModified(QTimeZone::UTC) < cutoff) {
                recordDir.remove(stray.fileName());
            }
        }
    }
    LoadRecord record = readLoadRecord();
    if (!record.loading.isEmpty()) {
        if (record.pid != QCoreApplication::applicationPid() && !record.process.isEmpty()
            && processIdentity(record.pid) == record.process) {
            qCInfo(lcFacetHost).noquote()
                << "FacetHost: process" << record.pid << "is loading module" << record.loading;
        } else {
            const QString crashed = record.loading;
            record.loading.clear();
            record.pid = 0;
            record.process.clear();
            if (!record.disabled.contains(crashed)) {
                record.disabled.append(crashed);
            }
            if (writeLoadRecord(record)) {
                qCWarning(lcFacetHost).noquote()
                    << "FacetHost: module" << crashed
                    << "was loading when Facet last stopped unexpectedly; it stays disabled until it is retried";
            } else {
                // Unable to clear the loading field, the record would name the
                // module again at every start. Ignore it rather than disable
                // the module forever.
                record.disabled.removeAll(crashed);
                qCWarning(lcFacetHost).noquote()
                    << "FacetHost: module" << crashed << "was loading when Facet last stopped, but" << m_sentinelPath
                    << "cannot be written, so it is not disabled";
            }
        }
    }
    m_disabled = QSet<QString>(record.disabled.cbegin(), record.disabled.cend());

    QStringList found;
    const QMetaObject::Connection collect =
        connect(m_catalog.get(), &PhosphorRegistry::PluginCatalog::pluginAdded, this, [&found](const QString& id) {
            found.append(id);
        });
    m_catalog->scan();
    disconnect(collect);
    std::sort(found.begin(), found.end());

    QList<std::shared_ptr<Module>> parsed;
    for (const QString& id : std::as_const(found)) {
        const std::shared_ptr<Module> module = parseModule(id);
        if (!module) {
            continue;
        }
        m_modules.insert(id, module);
        if (module->state == ModuleState::Available) {
            parsed.append(module);
        }
    }

    // A disabled module that is not installed now stays on the list, so it
    // comes back disabled if it is installed again (at the next start or
    // while Facet runs). The list grows only by modules that crashed Facet.

    placeModules(parsed);
    for (const std::shared_ptr<Module>& module : std::as_const(parsed)) {
        if (module->state == ModuleState::Available && m_disabled.contains(module->metadata.id)) {
            disableAfterCrash(*module);
        }
    }

    resolveExtensions();
    m_controller->setExtensionProvider([this](const QString& pageId, const QString& slot) {
        return extensionsFor(pageId, slot);
    });
    for (const auto& module : std::as_const(m_modules)) {
        indexModule(*module);
    }
    indexExtensions();
    if (m_search) {
        connect(m_search.data(), &SearchController::queryChanged, this, [this]() {
            if (!m_search->query().isEmpty()) {
                loadSearchProviders();
            }
        });
    }

    connect(m_catalog.get(), &PhosphorRegistry::PluginCatalog::pluginAdded, this, &FacetHost::onPluginAdded);
    connect(m_catalog.get(), &PhosphorRegistry::PluginCatalog::pluginRemoved, this, &FacetHost::onPluginRemoved);
    m_holdsNavigationHook = m_controller->setNavigationHook(this, [this](const QString& pageId) {
        onNavigation(pageId);
    });
    if (!m_holdsNavigationHook) {
        qCWarning(lcFacetHost) << "FacetHost: another component holds the navigation hook, so opening a page loads "
                                  "neither its module nor the modules that extend it; call loadModule() instead";
    }

    // Announce what start() found, now that every placeholder and the hook
    // exist, so a slot reacting to it sees a complete sidebar. A slot can
    // move a module on (a retry), and transition() has then announced that
    // module itself. So what start() found is taken down first, and each
    // module is announced only while it is still as found.
    m_starting = false;
    struct Finding
    {
        QString id;
        std::shared_ptr<Module> module;
        quint64 transitions;
    };
    QList<Finding> findings;
    for (const QString& id : std::as_const(found)) {
        const std::shared_ptr<Module> module = m_modules.value(id);
        if (module && module->state != ModuleState::Available) {
            findings.append(Finding{id, module, module->transitions});
        }
    }
    const auto asFound = [this](const Finding& finding) {
        return m_modules.value(finding.id) == finding.module && finding.module->transitions == finding.transitions;
    };
    for (const Finding& finding : std::as_const(findings)) {
        if (!asFound(finding)) {
            continue;
        }
        const ModuleState state = finding.module->state;
        const QString reason = finding.module->reason;
        Q_EMIT moduleStateChanged(finding.id, state);
        if (state == ModuleState::Failed && asFound(finding)) {
            Q_EMIT moduleFailed(finding.id, reason);
        }
    }
    ensureCategoryNode(module->metadata.category);
    registerPlaceholders(*module);
    indexModule(*module);
    const QStringList before = m_extensionsByPage.keys();
    resolveExtensions();
    indexExtensions();
    if (m_searchProvidersLoaded && module->metadata.searchProviders) {
        QString error;
        if (!loadModule(moduleId, &error)) {
            qCWarning(lcFacetHost).noquote()
                << "FacetHost: module" << moduleId << "has search providers but did not load -" << error;
        }
    }
    QSet<QString> touched(before.cbegin(), before.cend());
    for (auto it = m_extensionsByPage.cbegin(); it != m_extensionsByPage.cend(); ++it) {
        touched.insert(it.key());
    }
    auto module = std::make_shared<Module>();
    module->rawMetadata = plugin->metaData;
    QStringList errors;
    QStringList warnings;
    module->metadata = FacetModuleMetadata::parse(plugin->metaData, m_locale, &errors, &warnings);
    for (const QString& warning : std::as_const(warnings)) {
        qCInfo(lcFacetHost).noquote() << "FacetHost: module" << moduleId << "metadata:" << warning;
    }
    if (!errors.isEmpty()) {
        // Recorded on the module before it is in m_modules, so transition()
        // would not find a listener-visible module yet. Set it directly; the
        // callers announce it.
        module->state = ModuleState::Failed;
        module->reason = QStringLiteral("invalid metadata: %1").arg(errors.join(QStringLiteral("; ")));
        module->retryable = false;
        qCWarning(lcFacetHost).noquote() << "FacetHost: module" << moduleId << "failed:" << module->reason;
        return module;
    }
    mergeCategories(*module);
    return module;
}

void FacetHost::mergeCategories(const Module& module)
{
    for (const FacetCategoryMetadata& category : module.metadata.categories) {
        const auto existing = m_categories.constFind(category.id);
        if (existing == m_categories.cend()) {
            m_categories.insert(category.id, category);
            continue;
        }
        // The first definition stands: the built-in categories, then modules
        // in id order. Say so when a later one disagrees.
        if (existing->name != category.name || existing->icon != category.icon || existing->order != category.order) {
            qCInfo(lcFacetHost).noquote() << "FacetHost: module" << module.metadata.id << "defines category"
                                          << category.id << "differently from an earlier definition, which stands";
        }
    }
}

void FacetHost::addModule(const QString& moduleId, bool offeredAgain)
{
    const std::shared_ptr<Module> module = parseModule(moduleId);
    if (!module) {
        return;
    }
    m_modules.insert(moduleId, module);
    if (module->state == ModuleState::Failed) {
        Q_EMIT moduleStateChanged(moduleId, module->state);
        Q_EMIT moduleFailed(moduleId, module->reason);
        // Installed, though not placed: an extension aimed at it is refused
        // from now on, where one aimed at a module that is not installed is
        // only inactive.
        updateExtensions();
        return;
    }
    placeModules({module});
    if (module->state == ModuleState::Available && m_disabled.contains(moduleId)) {
        disableAfterCrash(*module);
    }
    // A new module starts Available, which is not announced. One offered
    // again was Failed until now (onPluginAdded), so for it this is a change.
    if (offeredAgain && module->state == ModuleState::Available) {
        Q_EMIT moduleStateChanged(moduleId, ModuleState::Available);
    }

    // The new module can be the target that makes another module's extension
    // active, or extend pages itself.
    updateExtensions();
}

void FacetHost::onPluginAdded(const QString& moduleId)
{
    if (!m_controller) {
        return;
    }
    const std::shared_ptr<Module> existing = m_modules.value(moduleId);
    if (!existing) {
        addModule(moduleId);
        return;
    }
    if (existing->state != ModuleState::Failed) {
        return;
    }
    // Offered again, its extensions count once more, whatever state the
    // checks below leave it in. Resolved again in every case, also for a
    // module that was never removed (its library did not load, and its file
    // was replaced): going back to Available takes its error card off the
    // pages it extends, and only this loads it for the one that is open.
    existing->installed = true;
    auto updateOnceSettled = qScopeGuard([this] {
        updateExtensions();
    });
    if (!existing->nodeRegistered) {
        // It was never placed (its metadata was invalid, an id it needs was
        // taken, or its node could not be placed), so it has no placeholders
        // yet. Read it again and place it if it can be now. addModule
        // resolves the extensions itself once it has kept the module. When
        // the catalog no longer has the plugin it keeps nothing, and the
        // guard resolves them instead, for the extensions that aimed at the
        // module.
        m_modules.remove(moduleId);
        addModule(moduleId, true);
        if (m_modules.contains(moduleId)) {
            updateOnceSettled.dismiss();
        }
        return;
    }
    if (m_catalog->isLoaded(moduleId)) {
        // It failed after its library was mapped (its registerInto broke the
        // contract, say), and PluginCatalog::load hands out that same code
        // for as long as the process runs, whatever file is on disk now. A
        // retry would run the old code and fail the same way. A library that
        // never loaded is not mapped, and goes on to be tried again below.
        transition(*existing, ModuleState::Failed,
                   QStringLiteral("its file was offered again after its code had been loaded, so the file now on "
                                  "disk can be used only after a restart"),
                   false);
        return;
    }
    // Offered again: its file changed while its library was not loaded, or it
    // was removed and installed again. Its placeholders are already in the
    // sidebar and cannot move, so it can be tried again only when its
    // metadata still matches them and all of them are there.
    const std::optional<PhosphorRegistry::PluginMetadata> plugin = m_catalog->plugin(moduleId);
    const auto allPlaced = [this, &existing] {
        for (const FacetPageMetadata& page : existing->metadata.pages) {
            if (!m_controller->registry()->hasPage(pageId(existing->metadata.id, page.id))) {
                return false;
            }
        }
        return true;
    };
    if (plugin && plugin->metaData == existing->rawMetadata && !allPlaced()) {
        // Back to the reason it failed in the first place (a removal in
        // between replaced it).
        transition(*existing, ModuleState::Failed, PageNotPlaced, false);
        return;
    }
    if (plugin && plugin->metaData == existing->rawMetadata) {
        if (m_disabled.contains(moduleId)) {
            // Removing and reinstalling a module that crashed Facet does not
            // turn it back on; only a retry does.
            disableAfterCrash(*existing);
        } else {
            transition(*existing, ModuleState::Available, QString());
        }
    } else {
        transition(*existing, ModuleState::Failed,
                   QStringLiteral("its metadata changed on disk after Facet started, so it can be used only after a "
                                  "restart"),
                   false);
    }
}

void FacetHost::onPluginRemoved(const QString& moduleId)
{
    if (!m_controller) {
        return;
    }
    const std::shared_ptr<Module> module = m_modules.value(moduleId);
    if (!module) {
        return;
    }
    if (module->state == ModuleState::Loaded) {
        qCInfo(lcFacetHost).noquote() << "FacetHost: module" << moduleId
                                      << "was removed; it keeps running the code it loaded until Facet restarts";
        return;
    }
    // Its sections leave the pages they extend, and the extensions aimed at
    // its pages go quiet, as for a module that was never installed. Done
    // before the transition, so the pages are not told about an error card
    // for a section that is about to go.
    if (module->installed) {
        module->installed = false;
        updateExtensions();
    }
    transition(*module, ModuleState::Failed, QStringLiteral("its file was removed or is no longer accepted"), false);
}

bool FacetHost::moduleSortsBefore(const Module& a, const Module& b) const
{
    if (a.metadata.order != b.metadata.order) {
        return a.metadata.order < b.metadata.order;
    }
    const int byName = m_collator.compare(a.metadata.name, b.metadata.name);
    if (byName != 0) {
        return byName < 0;
    }
    return a.metadata.id < b.metadata.id;
}

bool FacetHost::categorySortsBefore(const FacetCategoryMetadata& a, const FacetCategoryMetadata& b) const
{
    if (a.order != b.order) {
        return a.order < b.order;
    }
    const int byName = m_collator.compare(a.name, b.name);
    if (byName != 0) {
        return byName < 0;
    }
    return a.id < b.id;
}

qsizetype FacetHost::siblingSlot(const QString& parentId,
                                 const std::function<bool(const QString& siblingId)>& sortsAfter) const
{
    const QList<PageRegistry::Entry> siblings = m_controller->registry()->childPages(parentId);
    for (qsizetype i = 0; i < siblings.size(); ++i) {
        if (sortsAfter(siblings.at(i).id)) {
            return i;
        }
    }
    return -1;
}

void FacetHost::ensureCategoryNode(const QString& categoryId)
{
    if (m_registeredCategoryNodes.contains(categoryId)) {
        return;
    }
    const FacetCategoryMetadata category = m_categories.value(categoryId);
    // Among the top-level entries, before the first category that sorts
    // after this one. The host application's own top-level pages are not
    // categories and keep their place.
    const qsizetype slot = siblingSlot(QString(), [this, &category](const QString& siblingId) {
        if (!siblingId.startsWith(CategoryPrefix)) {
            return false;
        }
        const auto other = m_categories.constFind(siblingId.mid(CategoryPrefix.size()));
        return other != m_categories.cend() && categorySortsBefore(category, *other);
    });
    PageRegistry::Entry entry;
    entry.id = categoryNodeId(categoryId);
    entry.title = category.name;
    entry.iconSource = category.icon;
    entry.isCollapsible = true;
    auto placeholder = std::make_unique<FacetPlaceholderPage>(entry.id, this, QString(), QString(), nullptr);
    entry.controller = placeholder.get();
    if (!m_controller->registry()->registerPage(std::move(entry), slot)) {
        return;
    }
    // Parented to the ApplicationController, whose registry keeps pointing
    // at it for as long as it lives, even if this host goes first.
    placeholder.release()->setParent(m_controller.data());
    m_registeredCategoryNodes.insert(categoryId);
}

FacetPlaceholderPage* FacetHost::placeholder(const QString& id)
{
    PageRegistry::Entry entry;
    entry.id = id;
    entry.parentId = parentId;
    entry.title = title;
    entry.iconSource = icon;
    entry.qmlSource = qmlSource;
    entry.isCollapsible = isCollapsible;
    if (page) {
        entry.visibility = page->visibility;
        entry.hasDividerAfter = page->dividerAfter;
        if (!page->counterpart.isEmpty()) {
            entry.counterpartId = page->counterpart.contains(QLatin1Char(':'))
                ? page->counterpart
                : pageId(module->metadata.id, page->counterpart);
        }
    }
    // Not tracked as a staging domain: it is never dirty.
    auto placeholder = std::make_unique<FacetPlaceholderPage>(id, this, module ? module->metadata.id : QString(),
                                                              module ? module->metadata.name : QString(), nullptr);
    entry.controller = placeholder.get();
    qsizetype slot = pageSlot;
    if (module && !page) {
        // A module node: before the first sibling module that sorts after
        // it. Under a category, entries that are not module nodes are pages
        // placed in the category directly, which come after the modules.
        // Under a module node, they are that module's own pages, which come
        // before its nested modules.
        const bool underCategory = parentId.startsWith(CategoryPrefix);
        slot = siblingSlot(parentId, [this, module, underCategory](const QString& siblingId) {
            const std::shared_ptr<Module> other = m_modules.value(siblingId);
            if (!other || !other->nodeRegistered || other.get() == module) {
                return underCategory;
            }
            return moduleSortsBefore(*module, *other);
        });
    }
    if (!m_controller->registry()->registerPage(std::move(entry), slot)) {
        return false;
    }
    // Parented to the ApplicationController, whose registry keeps pointing
    // at it for as long as it lives, even if this host goes first.
    placeholder.release()->setParent(m_controller.data());
    return true;
}

bool FacetHost::canRetry(const Module& module)
{
    // A module that failed before binding anything can be tried again. One
    // with invalid metadata has no placeholder pages to bind into, and one
    // that bound pages keeps them: loading it twice would bind controllers
    // into pages that already have them.
    return module.state == ModuleState::DisabledAfterCrash
        || (module.state == ModuleState::Failed && module.nodeRegistered && module.boundPages.isEmpty());
}

void FacetHost::updateUnavailablePages(const Module& module)
{
    const bool retryable = canRetry(module);
    for (const FacetPageMetadata& page : module.metadata.pages) {
        FacetPlaceholderPage* const placeholder = m_placeholders.value(pageId(module.metadata.id, page.id));
        if (placeholder) {
            placeholder->setUnavailable(module.reason, retryable);
        }
    }
}

void FacetHost::registerPlaceholders(Module& module)
{
    PageRegistry* const registry = m_controller->registry();
    std::stable_sort(modules.begin(), modules.end(), [this](const auto& a, const auto& b) {
        return moduleSortsBefore(*a, *b);
    });

    // A module whose id is already a page id (one of the host application's
    // own pages) would take over that page in owningModule.
    // The same for its pages: binding into a page id the host already uses
    // would take that page over.
    for (auto it = modules.begin(); it != modules.end();) {
        const FacetModuleMetadata& metadata = (*it)->metadata;
        QString taken = registry->hasPage(metadata.id) ? metadata.id : QString();
        for (const FacetPageMetadata& page : metadata.pages) {
            if (taken.isEmpty() && registry->hasPage(pageId(metadata.id, page.id))) {
                taken = pageId(metadata.id, page.id);
            }
        }
        const QString scoped = pageId(metadata.id, page.id);
        FacetPlaceholderPage* const stand = placeholder(scoped);
        stand->setRetry([this, moduleId = metadata.id]() {
            QString error;
            if (!retryModule(moduleId, &error)) {
                qCWarning(lcFacetHost).noquote() << "FacetHost: retrying module" << moduleId << "failed -" << error;
            }
        });
        m_controller->registerPage(stand, parent, page.name, UnavailablePageUrl, page.icon,
                                   hasChildren.contains(page.id));
    }
    updateUnavailablePages(module);
}

QString FacetHost::owningModule(const QString& pageId) const
{
    if (pageId.startsWith(CategoryPrefix)) {
        return QString();
    }
    // The module's node, or one of the pages its metadata declares. A host
    // page that merely starts with `<module>:` is not the module's, and
    // opening it must not load the module.
    const qsizetype colon = pageId.indexOf(QLatin1Char(':'));
    const QString candidate = colon > 0 ? pageId.left(colon) : pageId;
    const std::shared_ptr<Module> module = m_modules.value(candidate);
    if (!module) {
        return QString();
    }
    if (colon > 0 && !module->metadata.page(pageId.mid(colon + 1))) {
        return QString();
    }
    return candidate;
}

bool FacetHost::navigatedElsewhere(const QString& landing, quint64 navigations, const QString& pageId) const
{
    // Away and back to the page being left still counts: the controller drops
    // the outer navigation either way.
    const QString now = m_controller->currentPageId();
    return now != pageId && (now != landing || m_navigations != navigations);
}

void FacetHost::onNavigation(const QString& pageId)
{
    // The hook runs before the controller moves, so the current page is still
    // the one being left. A slot reacting to a load that navigates elsewhere
    // on its own moves it, and that newer navigation wins: nothing more is
    // loaded for this one. One that lands on this same page lets it go on.
    const QString landing = m_controller->currentPageId();
    const quint64 navigations = ++m_navigations;
    // Loads below finish their own pages through this navigation, not on
    // their own (showSectionsOn).
    const QString outerOpening = std::exchange(m_openingPage, pageId);
    const auto restore = qScopeGuard([this, &outerOpening] {
        m_openingPage = outerOpening;
    });
    // The page's own module, then every module that adds a section to it, so
    // the page shows complete on its first paint.
    const QString owner = owningModule(pageId);
    if (const std::shared_ptr<Module> module = m_modules.value(owner);
        module && module->state == ModuleState::Available) {
        QString error;
        if (!loadModule(owner, &error)) {
            // The placeholder page says why and offers a retry.
            qCWarning(lcFacetHost).noquote()
                << "FacetHost: opening" << pageId << "could not load module" << owner << "-" << error;
        }
        if (navigatedElsewhere(landing, navigations, pageId)) {
            return;
        }
    }
    loadExtenders(pageId, landing, navigations);
}

void FacetHost::loadExtenders(const QString& pageId, const QString& landing, quint64 navigations)
{
    // While a module loads, canLoadNow refuses every other load, so nothing
    // can be loaded for the page now. It is owed instead, and the load that
    // is running pays once it is over (loadOwedExtenders).
    if (!m_loadingModule.isEmpty()) {
        m_extendersOwed = true;
        return;
    }
    // A page whose own module did not load shows its placeholder, which has
    // no slots, so running the extenders' code would show nothing.
    const QString owner = owningModule(pageId);
    if (const std::shared_ptr<Module> module = m_modules.value(owner);
        !owner.isEmpty() && (!module || module->state != ModuleState::Loaded)) {
        return;
    }
    QStringList toLoad;
    const QList<ActiveExtension> extensions = m_extensionsByPage.value(pageId);
    for (const ActiveExtension& extension : extensions) {
        if (!toLoad.contains(extension.moduleId)) {
            toLoad.append(extension.moduleId);
        }
    }
    for (const QString& moduleId : std::as_const(toLoad)) {
        const std::shared_ptr<Module> module = m_modules.value(moduleId);
        if (!module || module->state != ModuleState::Available) {
            // A section of a module that did not load shows its error.
            continue;
        }
        if (!m_catalog->plugin(moduleId)) {
            // Withdrawn in the scan being announced: its pluginRemoved is
            // still on its way, and loading it now could only fail.
            continue;
        }
        QString error;
        if (!loadModule(moduleId, &error)) {
            qCWarning(lcFacetHost).noquote()
                << "FacetHost: opening" << pageId << "could not load module" << moduleId << "-" << error;
        }
        if (navigatedElsewhere(landing, navigations, pageId)) {
            return;
        }
    }
}

void FacetHost::loadOwedExtenders()
{
    // Every load comes through here once its outcome is settled, whatever
    // started it. A page that a slot opened while it ran, or whose
    // extensions changed then, could load nothing (loadExtenders). The page
    // on screen now gets what extends it, as opening it would have given
    // it. A page whose own module was refused gets nothing: loadExtenders
    // skips it, and its placeholder offers to load the module
    // (FacetPlaceholderPage::canRetry). The loads made here come through
    // here in turn, so a page one of their slots opens is paid the same way.
    if (!m_extendersOwed || !m_controller) {
        return;
    }
    m_extendersOwed = false;
    const QString shown = m_controller->currentPageId();
    loadExtenders(shown, shown, m_navigations);
}

void FacetHost::showSectionsOn(const Module& owner)
{
    // Collected first, so no slot runs while the maps are being walked. Only
    // pages with a section to list: one from a module that is not Available
    // (extensionsFor skips those, and each is announced when its module
    // loads, by transition()).
    QStringList pages;
    for (auto it = m_extensionsByPage.cbegin(); it != m_extensionsByPage.cend(); ++it) {
        if (owningModule(it.key()) != owner.metadata.id) {
            continue;
        }
        const bool listsSomething = std::any_of(it->cbegin(), it->cend(), [this](const ActiveExtension& extension) {
            const std::shared_ptr<Module> module = m_modules.value(extension.moduleId);
            return module && module->state != ModuleState::Available;
        });
        if (listsSomething) {
            pages.append(it.key());
        }
    }
    const QList<std::shared_ptr<Module>> modules = m_modules.values();
    for (const std::shared_ptr<Module>& other : modules) {
        if (other.get() != &owner && other->state == ModuleState::Loaded) {
            attachExtensions(*other);
        }
    }
    for (const QString& page : std::as_const(pages)) {
        m_controller->notifyExtensionsChanged(page);
    }
    // A retry on the open page: load what extends it, as opening it would
    // have. A navigation in progress does that itself, once it is done.
    if (m_holdsNavigationHook && m_openingPage.isEmpty()) {
        const QString current = m_controller->currentPageId();
        if (owningModule(current) == owner.metadata.id) {
            loadExtenders(current, current, m_navigations);
        }
    }
}

bool FacetHost::canLoadNow(const QString& moduleId, QString* errorString) const
{
    const auto fail = [errorString](const QString& message) {
        if (errorString) {
            *errorString = message;
        }
        return false;
    };
    if (!m_controller) {
        return fail(QStringLiteral("the ApplicationController is gone"));
    }
    // Every registration below is refused off the controller's thread, which
    // would leave a module marked loaded with nothing bound.
    if (QThread::currentThread() != m_controller->thread()) {
        return fail(QStringLiteral("module %1 can only be loaded on the GUI thread").arg(moduleId));
    }
    if (!m_loadingModule.isEmpty()) {
        // Reached from inside another module's load (a slot that navigated).
        // Running this one now would overwrite the load record of the one
        // still in registerInto, or run registerInto twice for the same
        // module.
        return fail(QStringLiteral("module %1 is still loading").arg(m_loadingModule));
    }
    return true;
}

bool FacetHost::loadModule(const QString& moduleId, QString* errorString)
{
    const auto fail = [errorString](const QString& message) {
        if (errorString) {
            *errorString = message;
        }
        return false;
    };
    const std::shared_ptr<Module> module = m_modules.value(moduleId);
    if (!module) {
        return fail(QStringLiteral("no module %1").arg(moduleId));
    }
    switch (module->state) {
    case ModuleState::Loaded:
        return true;
    case ModuleState::Failed:
    case ModuleState::DisabledAfterCrash:
        return fail(module->reason);
    case ModuleState::Available:
        break;
    }
    if (!canLoadNow(moduleId, errorString)) {
        return false;
    }
    // Held until the module's state is settled, so a slot reached while its
    // code runs or its pages bind (pageBound, a navigation) cannot run its
    // registerInto again. Released just before the transition that announces
    // the outcome, so a slot of that may load the next module.
    m_loadingModule = moduleId;
    const bool recorded = recordLoading(moduleId);
    const auto finishLoading = [this, recorded]() {
        clearLoading(recorded);
        m_loadingModule.clear();
    };
    // The way out of a failed load, after its transition. What the load
    // kept other pages from loading comes first (loadOwedExtenders). A slot
    // of the failure transition, or of those loads, may have retried the
    // module and loaded it, which is then the outcome to report.
    const auto failedWith = [this, &module, &fail](const QString& reason) {
        loadOwedExtenders();
        return module->state == ModuleState::Loaded || fail(reason);
    };

    QString loadError;
    QObject* const root = m_catalog->load(moduleId, &loadError);
    if (!root) {
        finishLoading();
        transition(*module, ModuleState::Failed, loadError);
        return failedWith(loadError);
    }
    auto* const facetModule = qobject_cast<IFacetModule*>(root);
    if (!facetModule) {
        finishLoading();
        const QString reason = QStringLiteral("its root object does not implement IFacetModule");
        transition(*module, ModuleState::Failed, reason, false);
        return failedWith(reason);
    }
    // The placeholders were built from the metadata read at start(). Code
    // loaded from a file that changed since then expects other pages, and
    // binding it would half-match them.
    const std::optional<PhosphorRegistry::PluginMetadata> offered = m_catalog->plugin(moduleId);
    if (!offered || offered->metaData != module->rawMetadata) {
        finishLoading();
        const QString reason =
            QStringLiteral("its metadata changed on disk after Facet started, so it can be used only after a restart");
        transition(*module, ModuleState::Failed, reason, false);
        return failedWith(reason);
    }

    FacetContext context(this, module->metadata);
    facetModule->registerInto(context);
    clearLoading(recorded);

    // Check the whole registration before anything takes effect.
    QStringList errors = context.m_errors;
    for (const FacetPageMetadata& page : std::as_const(module->metadata.pages)) {
        if (!context.m_registeredPages.contains(page.id)) {
            errors.append(QStringLiteral("did not register page %1").arg(page.id));
        }
    }
    for (const FacetExtensionMetadata& extension : std::as_const(module->metadata.extensions)) {
        if (!context.m_registeredExtensions.contains(extension.id)) {
            errors.append(QStringLiteral("did not register extension %1").arg(extension.id));
        }
    }
    module->domains = context.m_domains;
    module->searchProviders = context.m_searchProviders;
    if (!context.m_errors.isEmpty()) {
        const QString reason = context.m_errors.join(QStringLiteral("; "));
        setFailed(*module, reason);
        return fail(reason);
    }
    module->state = ModuleState::Loaded;
    module->reason.clear();

    // Its sections join the pages they are added to: dirty mark, reset, and
    // the pages' FacetSlots. Notified after the walk, since a slot handler
    // may navigate and so change the extension map.
    QStringList touched;
    for (auto it = m_extensionsByPage.cbegin(); it != m_extensionsByPage.cend(); ++it) {
        for (const auto& extension : it.value()) {
            if (extension->moduleId != moduleId) {
                continue;
            }
            const auto registered = module->extensions.constFind(extension->localId);
            if (registered != module->extensions.cend() && registered->domain) {
                m_controller->attachDomainToPage(registered->domain.data(), it.key());
                if (!touched.contains(it.key())) {
                    touched.append(it.key());
                }
            }
        }
    }
    for (const auto& page : std::as_const(context.m_pages)) {
        if (!page.controller) {
            errors.append(QStringLiteral("page %1's controller was deleted during registration").arg(page.localId));
        } else if (liveControllers.contains(page.controller.data())) {
            errors.append(QStringLiteral("page %1's controller is already another page's").arg(page.localId));
        }
    }
    for (const QPointer<StagingDomain>& domain : std::as_const(context.m_domains)) {
        if (!domain) {
            errors.append(QStringLiteral("a domain was deleted during registration"));
        } else if (m_controller->isTrackedDomain(domain.data())) {
            errors.append(QStringLiteral("registered a domain the application already tracks"));
        }
    }
    if (!errors.isEmpty()) {
        const QString reason = errors.join(QStringLiteral("; "));
        m_loadingModule.clear();
        transition(*module, ModuleState::Failed, reason);
        return failedWith(reason);
    }

    // From here on module code can run (an isDirty override while a domain
    // registers, a dirtyChanged or pageBound slot), so a domain or controller
    // the checks above found alive can be gone by the time it is used. Each
    // use checks again.
    //
    // context.m_domains holds the extensions' domains too, for the checks
    // above. Those join Apply only once their section is shown
    // (attachExtensions), so a section that is never shown never marks the
    // application dirty.
    QSet<const StagingDomain*> extensionDomains;
    for (const auto& extension : std::as_const(context.m_extensions)) {
        extensionDomains.insert(extension.domain.data());
    }
    for (const QPointer<StagingDomain>& domain : std::as_const(context.m_domains)) {
        if (domain && !extensionDomains.contains(domain.data()) && m_controller->registerDomain(domain.data())) {
            module->domains.append(domain);
        }
    }
    for (const auto& extension : std::as_const(context.m_extensions)) {
        // Recorded even when its domain is gone, so the section shows that
        // error (extensionsFor) instead of vanishing.
        module->extensions.insert(extension.localId, Module::Extension{extension.domain, extension.qmlSource});
        if (!extension.domain) {
            continue;
        }
        // Adopted now, like a registered domain, since one that stays
        // inactive is never registered.
        if (!extension.domain->parent()) {
            extension.domain->setParent(m_controller);
        }
        // A section whose domain goes shows an error instead, which its page
        // has to be told about.
        connect(
            extension.domain.data(), &QObject::destroyed, this,
            [this, moduleId]() {
                notifyExtendedPages(moduleId);
            },
            Qt::QueuedConnection);
    }
    for (const auto& page : std::as_const(context.m_pages)) {
        const QString scoped = pageId(moduleId, page.localId);
        if (!page.controller) {
            // Deleted by module code that ran after the checks. The page
            // keeps its placeholder.
            qCWarning(lcFacetHost).noquote()
                << "FacetHost: module" << moduleId << "deleted the controller of page" << scoped << "while it loaded";
            continue;
        }
        if (m_controller->bindPage(scoped, page.controller.data(), page.qmlSource)) {
            module->boundPages.append(scoped);
        } else {
            // Unreachable for a live controller after the checks above and
            // canLoadNow's thread check, which cover every other reason the
            // registry refuses a bind. Say so loudly if it ever is, since
            // what was bound before it stays bound.
            qCCritical(lcFacetHost).noquote() << "FacetHost: module" << moduleId << "page" << scoped
                                              << "passed every check and was still refused by the registry";
        }
    }
    // Its sections shown on pages whose module is loaded join them: Apply,
    // dirty mark and reset. transition() then tells those pages' FacetSlots.
    attachExtensions(*module);
    m_loadingModule.clear();
    transition(*module, ModuleState::Loaded, QString());
    showSectionsOn(*module);
    loadOwedExtenders();
    qCInfo(lcFacetHost).noquote() << "FacetHost: loaded module" << moduleId;
    return true;
}

bool FacetHost::retryModule(const QString& moduleId, QString* errorString)
{
    const std::shared_ptr<Module> module = m_modules.value(moduleId);
    if (module && canRetry(*module)) {
        module->state = ModuleState::Available;
        module->reason.clear();
    }
    if (!canRetry(moduleId)) {
        return loadModule(moduleId, errorString);
    }
    // Checked before the crash memory and the state are cleared, so a retry
    // that cannot run now leaves the module as it was.
    if (!canLoadNow(moduleId, errorString)) {
        return false;
    }
    if (module->state == ModuleState::DisabledAfterCrash) {
        m_disabled.remove(moduleId);
        persistDisabled();
    }
    transition(*module, ModuleState::Available, QString());
    return loadModule(moduleId, errorString);
}

bool FacetHost::canRetry(const QString& moduleId) const
{
    const std::shared_ptr<Module> module = m_modules.value(moduleId);
    if (!module) {
        return false;
    }
    switch (module->state) {
    case ModuleState::DisabledAfterCrash:
        return true;
    case ModuleState::Failed:
        // A failed load keeps nothing it registered, so loading again is
        // safe whenever the module's placeholders are up.
        return module->retryable && module->nodeRegistered;
    case ModuleState::Available:
    case ModuleState::Loaded:
        break;
    }
    return false;
}

void FacetHost::transition(Module& module, ModuleState state, const QString& reason, bool retryable)
{
    if (module.state == state && module.reason == reason && module.retryable == retryable) {
        return;
    }
    module.state = state;
    module.reason = reason;
    module.retryable = retryable;
    const quint64 transitions = ++module.transitions;
    if (state == ModuleState::Failed) {
        qCWarning(lcFacetHost).noquote() << "FacetHost: module" << module.metadata.id << "failed:" << reason;
    }
    if (m_starting) {
        return;
    }
    Q_EMIT moduleStateChanged(module.metadata.id, state);
    // A slot of that can move the module on (a retry that loads it). The
    // transition it made announced itself and told the pages, so nothing is
    // left to say here.
    if (module.transitions != transitions) {
        return;
    }
    if (state == ModuleState::Failed) {
        Q_EMIT moduleFailed(module.metadata.id, reason);
    } else if (state == ModuleState::Loaded) {
        Q_EMIT moduleLoaded(module.metadata.id);
    }
    // Its sections on other pages show it loaded, or its error card.
    notifyExtendedPages(module.metadata.id);
}

void FacetHost::attachExtensions(Module& module)
{
    // A copy, so the map cannot change under the walk: registering a domain
    // runs module code (its isDirty, a dirtyChanged slot).
    const QHash<QString, QList<ActiveExtension>> extensionsByPage = m_extensionsByPage;
    for (auto it = extensionsByPage.cbegin(); it != extensionsByPage.cend(); ++it) {
        // Shown only once the page's own module has loaded (extensionsFor).
        // Both that and the extension being active last, so a section that
        // joins here never goes unseen again.
        const std::shared_ptr<Module> pageOwner = m_modules.value(owningModule(it.key()));
        if (!pageOwner || pageOwner->state != ModuleState::Loaded) {
            continue;
        }
        for (const ActiveExtension& extension : it.value()) {
            if (extension.moduleId != module.metadata.id) {
                continue;
            }
            const auto registered = module.extensions.find(extension.localId);
            if (registered == module.extensions.end() || !registered->domain) {
                continue;
            }
            if (!registered->registered) {
                if (!m_controller->registerDomain(registered->domain.data())) {
                    continue;
                }
                registered->registered = true;
            }
            m_controller->attachDomainToPage(registered->domain.data(), it.key());
        }
    }
}

void FacetHost::notifyExtendedPages(const QString& moduleId)
{
    if (!m_controller) {
        return;
    }
    // Collected first, so no slot runs while the map is being walked.
    QStringList touched;
    for (auto it = m_extensionsByPage.cbegin(); it != m_extensionsByPage.cend(); ++it) {
        const bool extendsPage = std::any_of(it->cbegin(), it->cend(), [&moduleId](const ActiveExtension& extension) {
            return extension.moduleId == moduleId;
        });
        if (extendsPage) {
            touched.append(it.key());
        }
    }
    for (const QString& page : std::as_const(touched)) {
        m_controller->notifyExtensionsChanged(page);
    }
}

void FacetHost::addSearchProvider(ISearchProvider* provider)
{
    if (m_search) {
        m_search->registerProvider(provider);
    }
}

void FacetHost::indexModule(const Module& module)
{
    if (!m_search || !module.nodeRegistered) {
        return;
    }
    // The module's own keywords find every one of its pages.
    for (const FacetPageMetadata& page : module.metadata.pages) {
        m_search->setPageKeywords(pageId(module.metadata.id, page.id), page.keywords + module.metadata.keywords);
    }
    for (const FacetSearchEntryMetadata& item : module.metadata.search) {
        SearchEntry entry;
        entry.kind = item.section ? SearchEntry::Kind::Section : SearchEntry::Kind::Setting;
        entry.pageId = pageId(module.metadata.id, item.page);
        entry.anchor = item.anchor;
        entry.title = item.title;
        entry.keywords = item.keywords;
        entry.advancedOnly = item.advancedOnly;
        m_search->addEntry(entry);
    }
}

void FacetHost::indexExtensions()
{
    if (!m_search) {
        return;
    }
    // An extension is found as a section of the page it is on, at an anchor
    // that is its scoped id. Extensions only become active, never inactive,
    // while Facet runs, so each is added once.
    for (auto it = m_extensionsByPage.cbegin(); it != m_extensionsByPage.cend(); ++it) {
        for (const auto& active : it.value()) {
            const QString scoped = pageId(active->moduleId, active->localId);
            if (m_indexedExtensions.contains(scoped)) {
                continue;
            }
            m_indexedExtensions.insert(scoped);
            const FacetExtensionMetadata* const declared =
                m_modules.value(active->moduleId)->metadata.extension(active->localId);
            SearchEntry entry;
            entry.kind = SearchEntry::Kind::Section;
            entry.pageId = it.key();
            entry.anchor = scoped;
            entry.title = active->name;
            entry.keywords = declared ? declared->keywords : QStringList();
            m_search->addEntry(entry);
        }
    }
}

void FacetHost::loadSearchProviders()
{
    if (m_searchProvidersLoaded) {
        return;
    }
    m_searchProvidersLoaded = true;
    // Collected first: loading a module can add modules to the map.
    QStringList withProviders;
    for (auto it = m_modules.cbegin(); it != m_modules.cend(); ++it) {
        if (it.value()->metadata.searchProviders && it.value()->state == ModuleState::Available) {
            withProviders.append(it.key());
        }
    }
    for (const QString& moduleId : std::as_const(withProviders)) {
        QString error;
        if (!loadModule(moduleId, &error)) {
            qCWarning(lcFacetHost).noquote()
                << "FacetHost: module" << moduleId << "has search providers but did not load -" << error;
        }
    }
}

void FacetHost::resolveExtensions()
{
    m_extensionsByPage.clear();
    m_refusedExtensions.clear();
    for (auto moduleIt = m_modules.cbegin(); moduleIt != m_modules.cend(); ++moduleIt) {
        const Module& module = *moduleIt.value();
        if (!module.nodeRegistered || !module.installed) {
            continue; // invalid metadata, not placed or removed: nothing of it is shown
        }
        for (const FacetExtensionMetadata& extension : module.metadata.extensions) {
            const QString scoped = pageId(module.metadata.id, extension.id);
            const QString targetModuleId = extension.target.section(QLatin1Char(':'), 0, 0);
            const QString targetLocalPage = extension.target.section(QLatin1Char(':'), 1);
            const std::shared_ptr<Module> target = m_modules.value(targetModuleId);
            if (!target || !target->installed) {
                continue; // not installed: inactive, and quietly so
            }
            QString reason;
            if (!target->nodeRegistered) {
                reason = QStringLiteral(
                             "its target module %1 is installed but has invalid metadata or could not be "
                             "placed in the sidebar")
                             .arg(targetModuleId);
            } else if (!target->metadata.page(targetLocalPage)) {
                reason = QStringLiteral("its target page %1 does not exist").arg(extension.target);
            } else if (!m_controller->registry()->hasPage(extension.target)) {
                reason = QStringLiteral("its target page %1 has no place in the sidebar").arg(extension.target);
            } else if (const int offered = target->metadata.slotVersion(targetLocalPage, extension.slot);
                       offered == 0) {
                reason = QStringLiteral("page %1 has no slot %2").arg(extension.target, extension.slot);
            } else if (offered != extension.targetVersion) {
                reason = QStringLiteral("it is built for version %1 of slot %2 on %3, which is at version %4")
                             .arg(QString::number(extension.targetVersion), extension.slot, extension.target,
                                  QString::number(offered));
            }
            if (!reason.isEmpty()) {
                m_refusedExtensions.append({scoped, reason});
                continue;
            }
            m_extensionsByPage[extension.target].append(ActiveExtension{
                module.metadata.id,
                extension.id,
                extension.slot,
                extension.name,
                extension.order,
            });
        }
    }
    for (auto it = m_extensionsByPage.begin(); it != m_extensionsByPage.end(); ++it) {
        std::sort(it->begin(), it->end(), [](const ActiveExtension& a, const ActiveExtension& b) {
            if (a.order != b.order) {
                return a.order < b.order;
            }
            if (a.moduleId != b.moduleId) {
                return a.moduleId < b.moduleId;
            }
            return a.localId < b.localId;
        });
    }
    std::sort(m_refusedExtensions.begin(), m_refusedExtensions.end(),
              [](const RefusedExtension& a, const RefusedExtension& b) {
                  return a.id < b.id;
              });
    // Resolution runs again whenever a module comes or goes, so warn once per
    // refused extension, not once per pass.
    for (const RefusedExtension& refused : std::as_const(m_refusedExtensions)) {
        if (!m_warnedExtensions.contains(refused.id)) {
            m_warnedExtensions.insert(refused.id);
            qCWarning(lcFacetHost).noquote() << "FacetHost: skipping extension" << refused.id << "-" << refused.reason;
        }
    }
}

QHash<QString, QStringList> FacetHost::extensionIdsByPage() const
{
    QHash<QString, QStringList> ids;
    for (auto it = m_extensionsByPage.cbegin(); it != m_extensionsByPage.cend(); ++it) {
        ids.insert(it.key(), extensionsOn(it.key()));
    }
    return ids;
}

void FacetHost::updateExtensions()
{
    if (!m_controller) {
        return;
    }
    const QHash<QString, QStringList> before = extensionIdsByPage();
    const QList<RefusedExtension> refusedBefore = m_refusedExtensions;
    resolveExtensions();
    // A module loaded before its target arrived joins that page now. Walked
    // as a copy, like showSectionsOn, since attaching runs module code.
    const QList<std::shared_ptr<Module>> modules = m_modules.values();
    for (const std::shared_ptr<Module>& module : modules) {
        if (module->state == ModuleState::Loaded) {
            attachExtensions(*module);
        }
    }
    const QHash<QString, QStringList> after = extensionIdsByPage();
    const bool refusedChanged = refusedBefore.size() != m_refusedExtensions.size()
        || !std::equal(refusedBefore.cbegin(), refusedBefore.cend(), m_refusedExtensions.cbegin(),
                       [](const RefusedExtension& a, const RefusedExtension& b) {
                           return a.id == b.id && a.reason == b.reason;
                       });
    // Only the pages whose sections changed: a FacetSlot rebuilds what it
    // shows on every notice.
    QSet<QString> pages(QSet<QString>(before.keyBegin(), before.keyEnd()));
    pages.unite(QSet<QString>(after.keyBegin(), after.keyEnd()));
    QStringList changed;
    for (const QString& page : std::as_const(pages)) {
        if (before.value(page) != after.value(page)) {
            changed.append(page);
        }
    }
    std::sort(changed.begin(), changed.end());
    if (refusedChanged) {
        Q_EMIT refusedExtensionsChanged();
    }
    for (const QString& page : std::as_const(changed)) {
        m_controller->notifyExtensionsChanged(page);
    }
    // An extension that became active on the open page loads its module now,
    // as opening the page would have.
    if (m_holdsNavigationHook) {
        const QString current = m_controller->currentPageId();
        loadExtenders(current, current, m_navigations);
    }
}

QString FacetHost::firstPlacedPage(const Module& module) const
{
    for (const FacetPageMetadata& page : module.metadata.pages) {
        const QString scoped = pageId(module.metadata.id, page.id);
        if (m_controller->registry()->hasPage(scoped)) {
            return scoped;
        }
    }
    return QString();
}

QVariantList FacetHost::extensionsFor(const QString& pageId, const QString& slot) const
{
    QVariantList list;
    // A page whose own module is not loaded shows its placeholder instead of
    // its QML, so no section is listed for it.
    const std::shared_ptr<Module> owner = m_modules.value(owningModule(pageId));
    if (!owner || owner->state != ModuleState::Loaded) {
        return list;
    }
    const QList<ActiveExtension> extensions = m_extensionsByPage.value(pageId);
    for (const ActiveExtension& extension : extensions) {
        if (extension.slot != slot) {
            continue;
        }
        const std::shared_ptr<Module> module = m_modules.value(extension.moduleId);
        if (!module) {
            continue;
        }
        QVariantMap entry;
        entry.insert(QStringLiteral("id"), FacetHost::pageId(extension.moduleId, extension.localId));
        entry.insert(QStringLiteral("moduleId"), extension.moduleId);
        entry.insert(QStringLiteral("moduleName"), module->metadata.name);
        entry.insert(QStringLiteral("name"), extension.name);
        entry.insert(QStringLiteral("modulePageId"), firstPlacedPage(*module));
        switch (module->state) {
        case ModuleState::Available:
            // Not loaded yet. Opening the page, or the extension turning
            // active while the page is open, loads it (loadExtenders).
            continue;
        case ModuleState::Loaded: {
            const auto registered = module->extensions.constFind(extension.localId);
            if (registered == module->extensions.cend()) {
                continue;
            }
            if (!registered->domain) {
                entry.insert(QStringLiteral("error"), QStringLiteral("the section's staging domain was deleted"));
                break;
            }
            entry.insert(QStringLiteral("qmlSource"), registered->qmlSource);
            entry.insert(QStringLiteral("domain"), QVariant::fromValue<QObject*>(registered->domain.data()));
            break;
        }
        case ModuleState::DisabledAfterCrash:
            entry.insert(QStringLiteral("moduleFailed"), true);
            entry.insert(QStringLiteral("disabledAfterCrash"), true);
            entry.insert(QStringLiteral("error"), module->reason);
            break;
        case ModuleState::Failed:
            entry.insert(QStringLiteral("moduleFailed"), true);
            entry.insert(QStringLiteral("error"), module->reason);
            break;
        }
        list.append(entry);
    }
    return list;
}

QList<FacetHost::RefusedExtension> FacetHost::refusedExtensions() const
{
    return m_refusedExtensions;
}

QStringList FacetHost::extensionsOn(const QString& pageId) const
{
    QStringList ids;
    const QList<ActiveExtension> extensions = m_extensionsByPage.value(pageId);
    for (const ActiveExtension& extension : extensions) {
        ids.append(FacetHost::pageId(extension.moduleId, extension.localId));
    }
    return ids;
}

void FacetHost::disableAfterCrash(Module& module)
{
    module.state = ModuleState::Failed;
    module.reason = reason;
    updateUnavailablePages(module);
    qCWarning(lcFacetHost).noquote() << "FacetHost: module" << module.metadata.id << "failed:" << reason;
    Q_EMIT moduleFailed(module.metadata.id, reason);
}

QStringList FacetHost::moduleIds() const
{
    QStringList ids = m_modules.keys();
    std::sort(ids.begin(), ids.end());
    return ids;
}

std::optional<FacetHost::ModuleState> FacetHost::state(const QString& moduleId) const
{
    const std::shared_ptr<Module> module = m_modules.value(moduleId);
    if (!module) {
        return std::nullopt;
    }
    return module->state;
}

QString FacetHost::stateReason(const QString& moduleId) const
{
    const std::shared_ptr<Module> module = m_modules.value(moduleId);
    return module ? module->reason : QStringLiteral("no module %1").arg(moduleId);
}

std::optional<FacetModuleMetadata> FacetHost::metadata(const QString& moduleId) const
{
    const std::shared_ptr<Module> module = m_modules.value(moduleId);
    if (!module) {
        return std::nullopt;
    }
    return module->metadata;
}

QList<PhosphorRegistry::RefusedPlugin> FacetHost::refusedModules() const
{
    return m_catalog->refused();
}

QList<StagingDomain*> FacetHost::moduleDomains(const QString& moduleId) const
{
    QList<StagingDomain*> domains;
    const std::shared_ptr<Module> module = m_modules.value(moduleId);
    if (module) {
        for (const QPointer<StagingDomain>& domain : module->domains) {
            if (domain) {
                domains.append(domain.data());
            }
        }
    }
    return domains;
}

QList<FacetHost::ModuleExtension> FacetHost::moduleExtensions(const QString& moduleId) const
{
    QList<ModuleExtension> extensions;
    const std::shared_ptr<Module> module = m_modules.value(moduleId);
    if (!module) {
        return extensions;
    }
    for (const FacetExtensionMetadata& declared : module->metadata.extensions) {
        const auto registered = module->extensions.constFind(declared.id);
        if (registered != module->extensions.cend()) {
            extensions.append(ModuleExtension{declared.id, registered->qmlSource, registered->domain.data()});
        }
    }
    return extensions;
}

PhosphorConfig::IBackend*
FacetHost::sharedConfigBackend(const QString& path,
                               const std::function<std::unique_ptr<PhosphorConfig::IBackend>(const QString&)>& create)
{
    // The backends went with the ApplicationController.
    if (!m_configBackends) {
        return nullptr;
    }
    const QString key = configFileKey(path);
    const auto existing = m_configBackends->backends.constFind(key);
    if (existing != m_configBackends->backends.cend()) {
        return existing->get();
    }
    // The backends stay keyed by the file the module named. A redirect
    // (setConfigRedirect) only changes where that file's backend is made:
    // the same path again, under the redirect directory, which is created
    // because the module could not know to.
    QString file = key;
    if (!m_configRedirect.isEmpty()) {
        file = QDir::cleanPath(m_configRedirect + QLatin1Char('/') + key);
        QDir().mkpath(QFileInfo(file).absolutePath());
    }
    std::unique_ptr<PhosphorConfig::IBackend> created = create ? create(file) : nullptr;
    // create is module code, so look again before using what it can have
    // changed.
    if (!m_configBackends) {
        return nullptr;
    }
    // It can have opened this same file through the host. The backend that
    // call shared is already in use, so it stands, and the one made here is
    // dropped rather than put in its place. That holds when create returned
    // null too: the file's shared backend is the answer whoever made it.
    if (const auto nested = m_configBackends->backends.constFind(key); nested != m_configBackends->backends.cend()) {
        return nested->get();
    }
    if (!created) {
        return nullptr;
    }
    PhosphorConfig::IBackend* const backend = created.get();
    m_configBackends->backends.insert(key, std::shared_ptr<PhosphorConfig::IBackend>(std::move(created)));
    return backend;
}

PhosphorConfig::IBackend* FacetHost::configBackend(const QString& path) const
{
    // No backends once the ApplicationController is gone. And no module can
    // have opened a relative path (FacetContext::configBackend refuses one),
    // while resolving it against the working directory could name a file
    // one did open.
    if (!m_configBackends || !QDir::isAbsolutePath(path)) {
        return nullptr;
    }
    const QString key = configFileKey(path);
    const auto existing = m_configBackends->backends.constFind(key);
    return existing != m_configBackends->backends.cend() ? existing->get() : nullptr;
}

QList<ISearchProvider*> FacetHost::searchProviders(const QString& moduleId) const
{
    const std::shared_ptr<Module> module = m_modules.value(moduleId);
    return module ? module->searchProviders : QList<ISearchProvider*>();
}

QStringList FacetHost::boundPages(const QString& moduleId) const
{
    const std::shared_ptr<Module> module = m_modules.value(moduleId);
    return module ? module->boundPages : QStringList();
}

FacetHost::LoadRecord FacetHost::readLoadRecord() const
{
    LoadRecord record;
    if (m_sentinelPath.isEmpty()) {
        return record;
    }
    QFile file(m_sentinelPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return record;
    }
    const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
    record.loading = json.value(RecordLoadingKey).toString();
    record.pid = json.value(RecordPidKey).toInteger();
    record.process = json.value(RecordProcessKey).toString();
    for (const QJsonValue& id : json.value(RecordDisabledKey).toArray()) {
        if (id.isString() && !id.toString().isEmpty() && !record.disabled.contains(id.toString())) {
            record.disabled.append(id.toString());
        }
    }
    return record;
}

bool FacetHost::writeLoadRecord(const LoadRecord& record, RecordWrite mode) const
{
    if (m_sentinelPath.isEmpty()) {
        return false;
    }
    QJsonObject json;
    if (!record.loading.isEmpty()) {
        json.insert(RecordLoadingKey, record.loading);
        json.insert(RecordPidKey, record.pid);
        json.insert(RecordProcessKey, record.process);
    }
    if (!record.disabled.isEmpty()) {
        json.insert(RecordDisabledKey, QJsonArray::fromStringList(record.disabled));
    }
    QDir().mkpath(QFileInfo(m_sentinelPath).absolutePath());
    const QByteArray bytes = QJsonDocument(json).toJson(QJsonDocument::Compact);
    // Atomic replace in both modes, because the file also holds the disabled
    // list, which a write cut short by a crash must not lose.
    //
    // A record that is a symbolic link takes the QSaveFile path: it writes
    // through the link to its target, where a rename would put a regular file
    // in place of the link and leave the target stale.
    const QFileInfo existing(m_sentinelPath);
    if (mode == RecordWrite::ProcessCrashSafe && !existing.isSymLink()) {
        // QSaveFile refuses to replace a record that is not writable, and so
        // does this path, so both modes fail on the same file.
        if (existing.exists() && !existing.isWritable()) {
            qCWarning(lcFacetHost).noquote() << "FacetHost: could not write the load record" << m_sentinelPath;
            return false;
        }
        // QSaveFile::commit() syncs the file to disk (an fdatasync), which
        // costs milliseconds on the GUI thread for each write around a
        // module load. Once written and renamed into place the record is in
        // the kernel, which is all a crash of this process needs. A power
        // loss can then lose the write or leave an empty record, which
        // forgets the disabled list: each module on it is loaded once more
        // and, if it still crashes Facet, disabled again.
        //
        // fileName() gives the file a name in the record's directory when
        // Qt opened it unnamed, and is empty when it cannot.
        //
        // QTemporaryFile creates the file owner-only. An existing record keeps
        // its own permissions, as QSaveFile keeps them.
        QTemporaryFile file(m_sentinelPath + QStringLiteral(".XXXXXX"));
        const bool written = file.open() && (!existing.exists() || file.setPermissions(existing.permissions()))
            && file.write(bytes) == bytes.size() && file.flush();
        const QString temporaryName = written ? file.fileName() : QString();
        if (!temporaryName.isEmpty()
            && std::rename(QFile::encodeName(temporaryName).constData(), QFile::encodeName(m_sentinelPath).constData())
                == 0) {
            // The name is the record's now. Removing the temporary file's
            // name on destruction would remove nothing, or whatever took the
            // old name since.
            file.setAutoRemove(false);
            return true;
        }
        qCWarning(lcFacetHost).noquote() << "FacetHost: could not write the load record" << m_sentinelPath;
        return false;
    }
    QSaveFile file(m_sentinelPath);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) < 0 || !file.commit()) {
        qCWarning(lcFacetHost).noquote() << "FacetHost: could not write the load record" << m_sentinelPath;
        return false;
    }
    return true;
}

bool FacetHost::recordLoading(const QString& moduleId)
{
    if (m_sentinelPath.isEmpty()) {
        return false;
    }
    LoadRecord record;
    record.loading = moduleId;
    record.pid = QCoreApplication::applicationPid();
    record.process = processIdentity(record.pid);
    record.disabled = QStringList(m_disabled.cbegin(), m_disabled.cend());
    std::sort(record.disabled.begin(), record.disabled.end());
    // The disabled list is written unchanged, so this write only has to
    // outlive a crash of the module about to load.
    return writeLoadRecord(record, RecordWrite::ProcessCrashSafe);
}

void FacetHost::clearLoading(bool recorded)
{
    // Nothing named the module when its record could not be written, so there
    // is nothing to take back.
    if (!recorded || m_sentinelPath.isEmpty()) {
        return;
    }
    // A record left naming the module would make the next start disable a
    // module that loaded fine, so try once more before giving up.
    if (!persistDisabled(RecordWrite::ProcessCrashSafe) && !persistDisabled(RecordWrite::ProcessCrashSafe)) {
        qCWarning(lcFacetHost).noquote() << "FacetHost: the load record" << m_sentinelPath << "still names module"
                                         << m_loadingModule
                                         << "as loading; the next start will treat it as having crashed";
    }
}

bool FacetHost::persistDisabled(RecordWrite mode)
{
    if (m_sentinelPath.isEmpty()) {
        return false;
    }
    LoadRecord record;
    record.disabled = QStringList(m_disabled.cbegin(), m_disabled.cend());
    std::sort(record.disabled.begin(), record.disabled.end());
    return writeLoadRecord(record, mode);
}

} // namespace PhosphorControl

#include "facethost.moc"
