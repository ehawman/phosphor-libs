// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include "PhosphorControl/ConfigValueSource.h"
#include "PhosphorControl/PageController.h"

#include <QQmlPropertyMap>
#include <QStringList>
#include <QVariantMap>

#include <memory>

namespace PhosphorControl {

/// One setting of a page: the anchor that the page shows it at, its key, and
/// the anchor of the section (card) that holds it.
struct PHOSPHORCONTROL_EXPORT ConfigEntry
{
    QString anchor;
    QString group;
    QString key;
    QString section = {};
};

/// The keys of @p entries, in their order.
PHOSPHORCONTROL_EXPORT ConfigKeyList configKeys(const QList<ConfigEntry>& entries);

/**
 * A page whose settings are data: a list of ConfigEntry over a
 * ConfigValueSource.
 *
 * The page binds each setting by its anchor, through `values`, a
 * QQmlPropertyMap. A write from QML goes to the source, which coerces it, and
 * the map then holds the coerced value:
 *
 * @code
 * SettingsSwitch {
 *     checked: root.controller.values.editorGridSnapping
 *     onToggled: newValue => root.controller.values.editorGridSnapping = newValue
 * }
 * @endcode
 *
 * `meta(anchor)` gives what the schema says about the key (type, default,
 * range, choices, description), so that a page shows no number of its own.
 *
 * The staging is generic over the keys: the page is dirty while a key differs
 * from the committed baseline, apply() commits the source, discard() puts the
 * keys back to the baseline and resetToDefaults() puts them to their defaults.
 * An app that stages the whole file in another domain overrides these.
 */
class PHOSPHORCONTROL_EXPORT ConfigPageController : public PageController
{
    Q_OBJECT
    QML_NAMED_ELEMENT(ConfigPageController)
    QML_UNCREATABLE("ConfigPageController is created in C++ with the data of its page.")

    /// The value of each setting, keyed by its anchor. QML reads and writes it.
    Q_PROPERTY(QQmlPropertyMap* values READ values CONSTANT)
    /// The anchors of the page, in the order of its data.
    Q_PROPERTY(QStringList anchors READ anchors CONSTANT)

public:
    /// A key that @p source does not declare, or an anchor given twice, is
    /// left out with a warning.
    ConfigPageController(const QString& id, ConfigValueSource& source, const QList<ConfigEntry>& entries,
                         QObject* parent = nullptr);
    ~ConfigPageController() override;

    QQmlPropertyMap* values() const;
    QStringList anchors() const;
    /// The keys of the page, in the order of its data.
    ConfigKeyList keys() const;

    /// What the schema says about the setting at @p anchor: `group`, `key`,
    /// `type` (the QMetaType name), `defaultValue`, `minimum` and `maximum`
    /// (only for a key with a range), `choices` (the legal values, only for a
    /// key with choices) and `description`. Empty for an unknown anchor.
    Q_INVOKABLE QVariantMap meta(const QString& anchor) const;
    /// Whether the setting at @p anchor differs from the committed baseline.
    Q_INVOKABLE bool isModified(const QString& anchor) const;
    /// Put the settings at @p anchors to their schema defaults, staged. An
    /// unknown anchor is left out with a warning.
    Q_INVOKABLE void resetAnchors(const QStringList& anchors);
    /// Put the settings of the section at @p section to their schema
    /// defaults, staged. A section with no setting is left out with a warning.
    Q_INVOKABLE void resetSection(const QString& section);

    bool isDirty() const override;
    void apply() override;
    void discard() override;
    void resetToDefaults() override;

Q_SIGNALS:
    /// The value of a setting of the page moved, from any writer.
    void changed();

protected:
    ConfigValueSource& source() const;

private:
    class Private;
    std::unique_ptr<Private> d;
};

} // namespace PhosphorControl
