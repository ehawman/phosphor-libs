// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

// AboutPageShell, created as an app creates it: the page completes without a
// QML warning, and its content column fills the padded width of the page.

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QRegularExpression>
#include <QTest>

#include <memory>

class TestAboutPageShell : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        // Fails the test on every warning the QML engine reports against a
        // location: a .qml or .js file, or <Unknown File> for a component
        // built from data.
        QTest::failOnWarning(QRegularExpression(QStringLiteral("(\\.(qml|js)|<Unknown File>):\\d+")));
    }

    void theContentColumnFillsThePageWithNoAnchorWarning()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            "import org.phosphor.control\n"
            "AboutPageShell {\n"
            "    width: 800\n"
            "    height: 600\n"
            "    appName: \"Test\"\n"
            "    appVersion: \"1.0\"\n"
            "    description: \"A test application.\"\n"
            "}\n",
            QUrl());
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));

        // The description label is a direct child of the shell's content
        // column.
        QQuickItem* const label =
            findByText(qobject_cast<QQuickItem*>(root.get()), QStringLiteral("A test application."));
        QVERIFY(label);
        QQuickItem* const column = label->parentItem();
        QVERIFY(column);
        QQuickItem* const area = column->parentItem();
        QVERIFY(area);
        QTRY_VERIFY(area->width() > 0);
        QCOMPARE(column->x(), 0.0);
        QCOMPARE(column->width(), area->width());
    }

private:
    // The first descendant of @p item whose text property is @p text.
    static QQuickItem* findByText(QQuickItem* item, const QString& text)
    {
        if (!item) {
            return nullptr;
        }
        const QList<QQuickItem*> children = item->childItems();
        for (QQuickItem* child : children) {
            if (child->property("text").toString() == text) {
                return child;
            }
            if (QQuickItem* found = findByText(child, text)) {
                return found;
            }
        }
        return nullptr;
    }
};

QTEST_MAIN(TestAboutPageShell)
#include "test_about_page_shell.moc"
