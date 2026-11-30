// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

// The range of a key as data: RangeValidator, the clamp factories, and
// KeyDef::range() / Schema::rangeFor() reading the range back.

#include <PhosphorConfig/Schema.h>

#include <QTest>

#include <limits>

namespace PhosphorConfig::tests {

class TestSchemaRange : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void clampDouble_boundsAndNaN()
    {
        const RangeValidator v = clampDouble(0.1, 0.9);
        QCOMPARE(v(0.5).toDouble(), 0.5);
        QCOMPARE(v(2.0).toDouble(), 0.9);
        QCOMPARE(v(-1.0).toDouble(), 0.1);
        QCOMPARE(v(std::numeric_limits<double>::quiet_NaN()).toDouble(), 0.1);
        QCOMPARE(v.range().minimum.toDouble(), 0.1);
        QCOMPARE(v.range().maximum.toDouble(), 0.9);
    }

    void clampInt_bounds()
    {
        const RangeValidator v = clampInt(2, 8);
        QCOMPARE(v(5).toInt(), 5);
        QCOMPARE(v(20).toInt(), 8);
        QCOMPARE(v(QStringLiteral("not a number")).toInt(), 2);
    }

    void clampIntOrDefault_fallbackAndRounding()
    {
        const RangeValidator v = clampIntOrDefault(1, 10, 4);
        QCOMPARE(v(QStringLiteral("not a number")).toInt(), 4);
        QCOMPARE(v(3.6).toInt(), 4);
        QCOMPARE(v(0).toInt(), 1);
        QCOMPARE(v(1e12).toInt(), 10);
    }

    void keyDef_readsTheRangeBack()
    {
        const KeyDef ranged{QStringLiteral("Width"), 5, QMetaType::Int, QString(), clampInt(1, 9)};
        QVERIFY(ranged.range().has_value());
        QCOMPARE(ranged.range()->minimum.toInt(), 1);
        QCOMPARE(ranged.range()->maximum.toInt(), 9);
        // The validator still coerces through the std::function.
        QCOMPARE(ranged.validator(42).toInt(), 9);

        const KeyDef plain{QStringLiteral("Name"), QString(), QMetaType::QString};
        QVERIFY(!plain.range().has_value());

        const KeyDef otherValidator{QStringLiteral("Mode"), 0, QMetaType::Int, QString(), [](const QVariant& v) {
                                        return v;
                                    }};
        QVERIFY(!otherValidator.range().has_value());
    }

    void schema_rangeFor()
    {
        Schema schema;
        schema.groups[QStringLiteral("Window")] = {
            {QStringLiteral("Opacity"), 0.5, QMetaType::Double, QString(), clampDouble(0.0, 1.0)},
            {QStringLiteral("Title"), QString(), QMetaType::QString},
        };
        const auto range = schema.rangeFor(QStringLiteral("Window"), QStringLiteral("Opacity"));
        QVERIFY(range.has_value());
        QCOMPARE(range->maximum.toDouble(), 1.0);
        QVERIFY(!schema.rangeFor(QStringLiteral("Window"), QStringLiteral("Title")).has_value());
        QVERIFY(!schema.rangeFor(QStringLiteral("Window"), QStringLiteral("Missing")).has_value());
        QVERIFY(!schema.rangeFor(QStringLiteral("Missing"), QStringLiteral("Opacity")).has_value());
    }
};

} // namespace PhosphorConfig::tests

QTEST_MAIN(PhosphorConfig::tests::TestSchemaRange)
#include "test_schema_range.moc"
