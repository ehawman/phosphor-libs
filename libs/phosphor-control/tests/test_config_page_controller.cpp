// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

// ConfigPageController: a page bound to its settings as data. The source here
// is an in-memory stand-in with a staged value and a committed baseline for
// each key, coerced by its schema.

#include <PhosphorConfig/Schema.h>
#include <PhosphorControl/ConfigPageController.h>

#include <QJSEngine>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

namespace {

class FakeSource : public PhosphorControl::ConfigValueSource
{
public:
    FakeSource()
    {
        m_schema.groups[QStringLiteral("Editor")] = {
            {QStringLiteral("Grid"), true, QMetaType::Bool, QStringLiteral("Snap to a grid.")},
            {QStringLiteral("Interval"), 0.1, QMetaType::Double, QStringLiteral("Grid spacing."),
             PhosphorConfig::clampDouble(0.05, 0.5)},
            {QStringLiteral("Modifier"),
             0,
             QMetaType::Int,
             QString(),
             {},
             {{0, QStringLiteral("none")}, {1, QStringLiteral("shift")}}},
        };
        for (auto it = m_schema.groups.cbegin(); it != m_schema.groups.cend(); ++it) {
            for (const PhosphorConfig::KeyDef& def : *it) {
                m_staged[{it.key(), def.key}] = def.defaultValue;
            }
        }
        m_baseline = m_staged;
    }

    const PhosphorConfig::KeyDef* keyDef(const QString& group, const QString& key) const override
    {
        return m_schema.findKey(group, key);
    }
    QVariant value(const QString& group, const QString& key) const override
    {
        return m_staged.value({group, key});
    }
    void setValue(const QString& group, const QString& key, const QVariant& value) override
    {
        const PhosphorConfig::KeyDef* def = keyDef(group, key);
        const QVariant coerced = def->validator ? def->validator(value) : value;
        lastWrittenType = value.metaType();
        write({group, key}, coerced);
    }
    bool isModified(const QString& group, const QString& key) const override
    {
        return m_staged.value({group, key}) != m_baseline.value({group, key});
    }
    bool commit() override
    {
        ++commits;
        m_baseline = m_staged;
        Q_EMIT baselineChanged();
        return true;
    }
    void discard(const PhosphorControl::ConfigKeyList& keys) override
    {
        for (const auto& k : keys) {
            write(k, m_baseline.value(k));
        }
    }
    void reset(const PhosphorControl::ConfigKeyList& keys) override
    {
        for (const auto& k : keys) {
            write(k, m_schema.defaultFor(k.first, k.second));
        }
    }

    int commits = 0;
    QMetaType lastWrittenType;

private:
    void write(const PhosphorControl::ConfigKey& k, const QVariant& v)
    {
        if (m_staged.value(k) == v) {
            return;
        }
        m_staged[k] = v;
        Q_EMIT valueChanged(k.first, k.second);
    }

    PhosphorConfig::Schema m_schema;
    QHash<PhosphorControl::ConfigKey, QVariant> m_staged;
    QHash<PhosphorControl::ConfigKey, QVariant> m_baseline;
};

QList<PhosphorControl::ConfigEntry> editorEntries()
{
    return {
        {QStringLiteral("gridSnapping"), QStringLiteral("Editor"), QStringLiteral("Grid"), QStringLiteral("snapping")},
        {QStringLiteral("snapInterval"), QStringLiteral("Editor"), QStringLiteral("Interval"),
         QStringLiteral("snapping")},
        {QStringLiteral("snapModifier"), QStringLiteral("Editor"), QStringLiteral("Modifier")},
    };
}

} // namespace

class TestConfigPageController : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void values_holdTheSourceValues()
    {
        FakeSource source;
        PhosphorControl::ConfigPageController page(QStringLiteral("editor"), source, editorEntries());
        QCOMPARE(page.anchors(),
                 (QStringList{QStringLiteral("gridSnapping"), QStringLiteral("snapInterval"),
                              QStringLiteral("snapModifier")}));
        QCOMPARE(page.values()->value(QStringLiteral("gridSnapping")).toBool(), true);
        QCOMPARE(page.values()->value(QStringLiteral("snapInterval")).toDouble(), 0.1);
        QCOMPARE(page.keys().size(), 3);
    }

    void undeclaredKeyAndDuplicateAnchor_areLeftOut()
    {
        FakeSource source;
        auto entries = editorEntries();
        entries.append({QStringLiteral("missing"), QStringLiteral("Editor"), QStringLiteral("Nope")});
        entries.append({QStringLiteral("gridSnapping"), QStringLiteral("Editor"), QStringLiteral("Interval")});
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("does not declare")));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("given twice")));
        PhosphorControl::ConfigPageController page(QStringLiteral("editor"), source, entries);
        QCOMPARE(page.anchors().size(), 3);
    }

    void sourceChange_updatesTheMapAndEmitsChanged()
    {
        FakeSource source;
        PhosphorControl::ConfigPageController page(QStringLiteral("editor"), source, editorEntries());
        QSignalSpy changed(&page, &PhosphorControl::ConfigPageController::changed);
        QSignalSpy dirty(&page, &PhosphorControl::StagingDomain::dirtyChanged);
        source.setValue(QStringLiteral("Editor"), QStringLiteral("Grid"), false);
        QCOMPARE(page.values()->value(QStringLiteral("gridSnapping")).toBool(), false);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(dirty.count(), 1);
        QVERIFY(page.isDirty());
        QVERIFY(page.isModified(QStringLiteral("gridSnapping")));
        QVERIFY(!page.isModified(QStringLiteral("snapInterval")));
    }

    void qmlWrite_isTypedAndCoerced()
    {
        FakeSource source;
        PhosphorControl::ConfigPageController page(QStringLiteral("editor"), source, editorEntries());
        QJSEngine engine;
        QJSEngine::setObjectOwnership(&page, QJSEngine::CppOwnership);
        engine.globalObject().setProperty(QStringLiteral("page"), engine.newQObject(&page));

        // An integral JS number reaches the double key as a double.
        engine.evaluate(QStringLiteral("page.values.snapInterval = 0"));
        QCOMPARE(source.lastWrittenType, QMetaType::fromType<double>());
        // The source clamped it, and the map holds the coerced value.
        QCOMPARE(source.value(QStringLiteral("Editor"), QStringLiteral("Interval")).toDouble(), 0.05);
        QCOMPARE(page.values()->value(QStringLiteral("snapInterval")).toDouble(), 0.05);
        QCOMPARE(engine.evaluate(QStringLiteral("page.values.snapInterval")).toNumber(), 0.05);
    }

    void meta_comesFromTheSchema()
    {
        FakeSource source;
        PhosphorControl::ConfigPageController page(QStringLiteral("editor"), source, editorEntries());
        const QVariantMap interval = page.meta(QStringLiteral("snapInterval"));
        QCOMPARE(interval.value(QStringLiteral("minimum")).toDouble(), 0.05);
        QCOMPARE(interval.value(QStringLiteral("maximum")).toDouble(), 0.5);
        QCOMPARE(interval.value(QStringLiteral("defaultValue")).toDouble(), 0.1);
        QCOMPARE(interval.value(QStringLiteral("type")).toString(), QStringLiteral("double"));
        QCOMPARE(interval.value(QStringLiteral("description")).toString(), QStringLiteral("Grid spacing."));
        QVERIFY(!interval.contains(QStringLiteral("choices")));

        const QVariantMap grid = page.meta(QStringLiteral("gridSnapping"));
        QVERIFY(!grid.contains(QStringLiteral("minimum")));
        const QVariantMap modifier = page.meta(QStringLiteral("snapModifier"));
        QCOMPARE(modifier.value(QStringLiteral("choices")).toList(), (QVariantList{0, 1}));
        QVERIFY(page.meta(QStringLiteral("unknown")).isEmpty());
    }

    void staging_isGenericOverTheKeys()
    {
        FakeSource source;
        PhosphorControl::ConfigPageController page(QStringLiteral("editor"), source, editorEntries());
        QSignalSpy applied(&page, &PhosphorControl::StagingDomain::applyResult);
        QSignalSpy discarded(&page, &PhosphorControl::StagingDomain::discardResult);

        source.setValue(QStringLiteral("Editor"), QStringLiteral("Grid"), false);
        page.discard();
        QCOMPARE(discarded.count(), 1);
        QVERIFY(!page.isDirty());
        QCOMPARE(page.values()->value(QStringLiteral("gridSnapping")).toBool(), true);

        source.setValue(QStringLiteral("Editor"), QStringLiteral("Interval"), 0.3);
        page.apply();
        QCOMPARE(applied.count(), 1);
        QCOMPARE(applied.first().at(0).toBool(), true);
        QCOMPARE(source.commits, 1);
        QVERIFY(!page.isDirty());

        page.resetToDefaults();
        QCOMPARE(page.values()->value(QStringLiteral("snapInterval")).toDouble(), 0.1);
        QVERIFY(page.isDirty());
    }

    void resetAnchors_resetsOnlyThoseSettings()
    {
        FakeSource source;
        PhosphorControl::ConfigPageController page(QStringLiteral("editor"), source, editorEntries());
        source.setValue(QStringLiteral("Editor"), QStringLiteral("Grid"), false);
        source.setValue(QStringLiteral("Editor"), QStringLiteral("Interval"), 0.3);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("no setting at anchor")));
        page.resetAnchors({QStringLiteral("gridSnapping"), QStringLiteral("unknown")});
        QCOMPARE(page.values()->value(QStringLiteral("gridSnapping")).toBool(), true);
        QCOMPARE(page.values()->value(QStringLiteral("snapInterval")).toDouble(), 0.3);
    }

    void resetSection_resetsTheSettingsOfThatSection()
    {
        FakeSource source;
        PhosphorControl::ConfigPageController page(QStringLiteral("editor"), source, editorEntries());
        source.setValue(QStringLiteral("Editor"), QStringLiteral("Grid"), false);
        source.setValue(QStringLiteral("Editor"), QStringLiteral("Interval"), 0.3);
        source.setValue(QStringLiteral("Editor"), QStringLiteral("Modifier"), 1);
        page.resetSection(QStringLiteral("snapping"));
        QCOMPARE(page.values()->value(QStringLiteral("gridSnapping")).toBool(), true);
        QCOMPARE(page.values()->value(QStringLiteral("snapInterval")).toDouble(), 0.1);
        QCOMPARE(page.values()->value(QStringLiteral("snapModifier")).toInt(), 1);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("no setting in section")));
        page.resetSection(QStringLiteral("unknown"));
    }

    void configKeys_listsTheKeysInOrder()
    {
        const auto keys = PhosphorControl::configKeys(editorEntries());
        QCOMPARE(keys.size(), 3);
        QCOMPARE(keys.at(1), (PhosphorControl::ConfigKey{QStringLiteral("Editor"), QStringLiteral("Interval")}));
    }
};

QTEST_MAIN(TestConfigPageController)
#include "test_config_page_controller.moc"
