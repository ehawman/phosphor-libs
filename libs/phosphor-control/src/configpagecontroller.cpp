// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "PhosphorControl/ConfigPageController.h"

#include "configvaluemap_p.h"

#include <PhosphorConfig/Schema.h>

#include <QHash>
#include <QLoggingCategory>
#include <QMetaType>

#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcConfigPage, "phosphorcontrol.configpage")
}

namespace PhosphorControl {

ConfigKeyList configKeys(const QList<ConfigEntry>& entries)
{
    ConfigKeyList list;
    list.reserve(entries.size());
    for (const ConfigEntry& e : entries) {
        list.append({e.group, e.key});
    }
    return list;
}

ConfigValueMap::ConfigValueMap(Write write, QObject* parent)
    : QQmlPropertyMap(this, parent)
    , m_write(std::move(write))
{
}

QVariant ConfigValueMap::updateValue(const QString& key, const QVariant& input)
{
    return m_write(key, input);
}

class ConfigPageController::Private
{
public:
    ConfigValueSource* source = nullptr;
    QList<ConfigEntry> entries;
    QHash<QString, qsizetype> byAnchor;
    QHash<ConfigKey, QStringList> anchorsByKey;
    ConfigValueMap* values = nullptr;
    bool lastDirty = false;

    const ConfigEntry* entry(const QString& anchor) const
    {
        const auto it = byAnchor.constFind(anchor);
        return it == byAnchor.constEnd() ? nullptr : &entries.at(*it);
    }

    bool anyModified() const
    {
        for (const ConfigEntry& e : entries) {
            if (source->isModified(e.group, e.key)) {
                return true;
            }
        }
        return false;
    }

    /// The value in the type of the key, so a QML number reaches an int key as
    /// an int and a double key as a double.
    QVariant typed(const ConfigEntry& e, const QVariant& input) const
    {
        const PhosphorConfig::KeyDef* def = source->keyDef(e.group, e.key);
        if (!def || def->expectedType == QMetaType::UnknownType) {
            return input;
        }
        const QMetaType type(def->expectedType);
        QVariant converted = input;
        if (converted.metaType() != type && converted.canConvert(type) && converted.convert(type)) {
            return converted;
        }
        return input;
    }
};

ConfigPageController::ConfigPageController(const QString& id, ConfigValueSource& source,
                                           const QList<ConfigEntry>& entries, QObject* parent)
    : PageController(id, parent)
    , d(std::make_unique<Private>())
{
    d->source = &source;
    for (const ConfigEntry& e : entries) {
        if (!source.keyDef(e.group, e.key)) {
            qCWarning(lcConfigPage) << "page" << id << "anchor" << e.anchor << ": the schema does not declare"
                                    << e.group << e.key;
            continue;
        }
        if (e.anchor.isEmpty() || d->byAnchor.contains(e.anchor)) {
            qCWarning(lcConfigPage) << "page" << id << ": anchor" << e.anchor << "is empty or given twice";
            continue;
        }
        d->byAnchor.insert(e.anchor, d->entries.size());
        d->anchorsByKey[{e.group, e.key}].append(e.anchor);
        d->entries.append(e);
    }

    d->values = new ConfigValueMap(
        [this](const QString& anchor, const QVariant& input) -> QVariant {
            const ConfigEntry* e = d->entry(anchor);
            if (!e) {
                return input;
            }
            d->source->setValue(e->group, e->key, d->typed(*e, input));
            return d->source->value(e->group, e->key);
        },
        this);
    for (const ConfigEntry& e : std::as_const(d->entries)) {
        d->values->insert(e.anchor, source.value(e.group, e.key));
    }
    d->lastDirty = d->anyModified();

    const auto refreshDirty = [this]() {
        const bool dirty = d->anyModified();
        if (dirty != d->lastDirty) {
            d->lastDirty = dirty;
            Q_EMIT dirtyChanged();
        }
    };
    connect(&source, &ConfigValueSource::valueChanged, this,
            [this, refreshDirty](const QString& group, const QString& key) {
                const auto it = d->anchorsByKey.constFind({group, key});
                if (it == d->anchorsByKey.constEnd()) {
                    return;
                }
                const QVariant value = d->source->value(group, key);
                bool moved = false;
                for (const QString& anchor : *it) {
                    if (d->values->value(anchor) != value) {
                        d->values->insert(anchor, value);
                        moved = true;
                    }
                }
                refreshDirty();
                if (moved) {
                    Q_EMIT changed();
                }
            });
    connect(&source, &ConfigValueSource::baselineChanged, this, refreshDirty);
}

ConfigPageController::~ConfigPageController() = default;

QQmlPropertyMap* ConfigPageController::values() const
{
    return d->values;
}

QStringList ConfigPageController::anchors() const
{
    QStringList list;
    list.reserve(d->entries.size());
    for (const ConfigEntry& e : d->entries) {
        list.append(e.anchor);
    }
    return list;
}

ConfigKeyList ConfigPageController::keys() const
{
    return configKeys(d->entries);
}

QVariantMap ConfigPageController::meta(const QString& anchor) const
{
    const ConfigEntry* e = d->entry(anchor);
    if (!e) {
        return {};
    }
    const PhosphorConfig::KeyDef* def = d->source->keyDef(e->group, e->key);
    QVariantMap map{
        {QStringLiteral("group"), e->group},
        {QStringLiteral("key"), e->key},
        {QStringLiteral("defaultValue"), def->defaultValue},
        {QStringLiteral("description"), def->description},
    };
    if (def->expectedType != QMetaType::UnknownType) {
        map.insert(QStringLiteral("type"), QString::fromLatin1(QMetaType(def->expectedType).name()));
    }
    if (const auto range = def->range()) {
        map.insert(QStringLiteral("minimum"), range->minimum);
        map.insert(QStringLiteral("maximum"), range->maximum);
    }
    if (!def->choices.isEmpty()) {
        QVariantList choices;
        choices.reserve(def->choices.size());
        for (const PhosphorConfig::ChoiceDef& choice : def->choices) {
            choices.append(choice.value);
        }
        map.insert(QStringLiteral("choices"), choices);
    }
    return map;
}

bool ConfigPageController::isModified(const QString& anchor) const
{
    const ConfigEntry* e = d->entry(anchor);
    return e && d->source->isModified(e->group, e->key);
}

void ConfigPageController::resetAnchors(const QStringList& anchors)
{
    ConfigKeyList list;
    for (const QString& anchor : anchors) {
        if (const ConfigEntry* e = d->entry(anchor)) {
            list.append({e->group, e->key});
        } else {
            qCWarning(lcConfigPage) << "page" << id() << ": no setting at anchor" << anchor;
        }
    }
    if (!list.isEmpty()) {
        d->source->reset(list);
    }
}

void ConfigPageController::resetSection(const QString& section)
{
    ConfigKeyList list;
    for (const ConfigEntry& e : std::as_const(d->entries)) {
        if (e.section == section) {
            list.append({e.group, e.key});
        }
    }
    if (list.isEmpty()) {
        qCWarning(lcConfigPage) << "page" << id() << ": no setting in section" << section;
        return;
    }
    d->source->reset(list);
}

bool ConfigPageController::isDirty() const
{
    return d->lastDirty;
}

void ConfigPageController::apply()
{
    const bool ok = d->source->commit();
    Q_EMIT applyResult(ok, QString());
}

void ConfigPageController::discard()
{
    d->source->discard(keys());
    Q_EMIT discardResult(true, QString());
}

void ConfigPageController::resetToDefaults()
{
    d->source->reset(keys());
}

ConfigValueSource& ConfigPageController::source() const
{
    return *d->source;
}

} // namespace PhosphorControl
