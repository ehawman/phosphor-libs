// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <QQmlPropertyMap>

#include <functional>

namespace PhosphorControl {

/// The `values` map of a ConfigPageController. A write from QML goes to the
/// write function, and the map keeps what that function answers: the value
/// that the source holds after its coercion.
class ConfigValueMap : public QQmlPropertyMap
{
    Q_OBJECT

public:
    using Write = std::function<QVariant(const QString& anchor, const QVariant& input)>;

    ConfigValueMap(Write write, QObject* parent);

protected:
    QVariant updateValue(const QString& key, const QVariant& input) override;

private:
    Write m_write;
};

} // namespace PhosphorControl
