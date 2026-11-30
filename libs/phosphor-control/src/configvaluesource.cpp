// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "PhosphorControl/ConfigValueSource.h"

namespace PhosphorControl {

ConfigValueSource::ConfigValueSource(QObject* parent)
    : QObject(parent)
{
}

ConfigValueSource::~ConfigValueSource() = default;

} // namespace PhosphorControl
