// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include "phosphorcontrol_export.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QVariant>

#include <utility>

namespace PhosphorConfig {
struct KeyDef;
}

namespace PhosphorControl {

/// A config key, as (group, key).
using ConfigKey = std::pair<QString, QString>;
using ConfigKeyList = QList<ConfigKey>;

/**
 * The values that a ConfigPageController binds a page to.
 *
 * An app implements it over its own settings object, or over a
 * PhosphorConfig::Store. It holds the values of the keys, their committed
 * baseline (what Discard goes back to) and their schema. The page controller
 * keeps no copy of a value: it reads the source again when the source
 * announces a change.
 */
class PHOSPHORCONTROL_EXPORT ConfigValueSource : public QObject
{
    Q_OBJECT

public:
    explicit ConfigValueSource(QObject* parent = nullptr);
    ~ConfigValueSource() override;

    /// The schema entry of a key: default, type, range, choices and
    /// description. Null for a key that the schema does not declare.
    virtual const PhosphorConfig::KeyDef* keyDef(const QString& group, const QString& key) const = 0;

    /// The current value of a key, staged edits included.
    virtual QVariant value(const QString& group, const QString& key) const = 0;
    /// Stage a new value. The source coerces it by the schema, and announces
    /// valueChanged() when the value moved.
    virtual void setValue(const QString& group, const QString& key, const QVariant& value) = 0;

    /// Whether the value differs from the committed baseline.
    virtual bool isModified(const QString& group, const QString& key) const = 0;
    /// Write the staged values durably. Answers whether the write landed.
    virtual bool commit() = 0;
    /// Put each key back to its committed baseline.
    virtual void discard(const ConfigKeyList& keys) = 0;
    /// Put each key to its schema default, staged.
    virtual void reset(const ConfigKeyList& keys) = 0;

Q_SIGNALS:
    /// The value of a key moved. A listener reads it again with value().
    void valueChanged(const QString& group, const QString& key);
    /// The committed baseline moved (a commit, or a reload from disk), so
    /// isModified() can answer differently for any key.
    void baselineChanged();
};

} // namespace PhosphorControl
