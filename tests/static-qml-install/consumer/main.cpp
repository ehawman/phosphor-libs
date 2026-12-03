// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

// Checks that each static QML module is linked into this program, then creates
// main.qml, which uses one type of each. Exits 0 when all of it works.

#include <QGuiApplication>
#include <QJsonArray>
#include <QPluginLoader>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QStringList>
#include <QUrl>

#include <cstdio>
#include <memory>

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);

    // The URIs of the QML plugins linked into the program.
    QStringList linked;
    const auto plugins = QPluginLoader::staticPlugins();
    for (const QStaticPlugin& plugin : plugins) {
        const QJsonArray uris = plugin.metaData().value(QLatin1String("uri")).toArray();
        for (const auto& uri : uris) {
            linked.append(uri.toString());
        }
    }
    const QStringList expected{QStringLiteral("org.phosphor.animation"), QStringLiteral("Phosphor.Ipc"),
                               QStringLiteral("org.phosphor.surface"), QStringLiteral("org.phosphor.control")};
    bool ok = true;
    for (const QString& uri : expected) {
        if (!linked.contains(uri)) {
            std::fprintf(stderr, "no static plugin for %s is linked\n", qPrintable(uri));
            ok = false;
        }
    }
    if (!ok) {
        return 1;
    }

    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl::fromLocalFile(QStringLiteral(MAIN_QML)));
    std::unique_ptr<QObject> root(component.create());
    if (!root) {
        std::fprintf(stderr, "main.qml: %s\n", qPrintable(component.errorString()));
        return 1;
    }
    std::printf("loaded %s\n", qPrintable(expected.join(QLatin1String(", "))));
    return 0;
}
