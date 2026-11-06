// SPDX-FileCopyrightText: 2026 fuddlesworth
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <PhosphorControl/FacetModuleMetadata.h>

#include <QJsonDocument>
#include <QJsonParseError>
#include <QTest>

using namespace PhosphorControl;

namespace {

// Parse @p text as JSON, failing the calling test on a syntax error, so a
// typo in a row cannot turn its JSON into {} and pass on some other error.
bool json(const char* text, QJsonObject* out)
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray(text), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        qWarning() << "test JSON does not parse:" << error.errorString() << "at" << error.offset;
        return false;
    }
    *out = document.object();
    return true;
}

} // namespace

class TestFacetModuleMetadata : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void parsesAModule()
    {
        QJsonObject object;
        QVERIFY(json(R"({
            "Id": "placement", "ApiVersion": 1, "Name": "Window Placement", "Description": "Snap, tile, scroll",
            "Icon": "org.phosphor_works.PlasmaZones", "Category": "window-management", "Order": 10,
            "Keywords": ["snap", "tile"], "TranslationDomain": "facet-module-placement",
            "Categories": [ { "Id": "accessibility", "Name": "Accessibility", "Icon": "a11y", "Order": 70 } ],
            "Pages": [ { "Id": "snapping", "Name": "Snapping", "Icon": "snap", "Keywords": ["drag"],
                         "Visibility": "AdvancedOnly", "DividerAfter": true, "Counterpart": "other:page" },
                       { "Id": "pinned", "Name": "Pinned", "Category": "appearance" } ] })",
                     &object));
        QStringList errors;
        QStringList warnings;
        const FacetModuleMetadata metadata = FacetModuleMetadata::parse(object, QLocale::c(), &errors, &warnings);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QLatin1Char('\n'))));
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join(QLatin1Char('\n'))));
        QCOMPARE(metadata.id, QStringLiteral("placement"));
        QCOMPARE(metadata.apiVersion, 1);
        QCOMPARE(metadata.name, QStringLiteral("Window Placement"));
        QCOMPARE(metadata.description, QStringLiteral("Snap, tile, scroll"));
        QCOMPARE(metadata.icon, QStringLiteral("org.phosphor_works.PlasmaZones"));
        QCOMPARE(metadata.category, QStringLiteral("window-management"));
        QCOMPARE(metadata.order, 10);
        QCOMPARE(metadata.keywords, (QStringList{QStringLiteral("snap"), QStringLiteral("tile")}));
        QCOMPARE(metadata.translationDomain, QStringLiteral("facet-module-placement"));
        QCOMPARE(metadata.categories.size(), 1);
        QCOMPARE(metadata.categories.first().icon, QStringLiteral("a11y"));
        QCOMPARE(metadata.categories.first().order, 70);
        QCOMPARE(metadata.pages.size(), 2);
        const FacetPageMetadata* const snapping = metadata.page(QStringLiteral("snapping"));
        QVERIFY(snapping);
        QCOMPARE(snapping->icon, QStringLiteral("snap"));
        QCOMPARE(snapping->keywords, QStringList{QStringLiteral("drag")});
        QCOMPARE(snapping->visibility, PageRegistry::PageVisibility::AdvancedOnly);
        QVERIFY(snapping->dividerAfter);
        QCOMPARE(snapping->counterpart, QStringLiteral("other:page"));
        QCOMPARE(metadata.page(QStringLiteral("pinned"))->category, QStringLiteral("appearance"));
        QVERIFY(!metadata.page(QStringLiteral("nope")));
    }

    void picksTheBestTranslation_data()
    {
        QTest::addColumn<QString>("locale");
        QTest::addColumn<QString>("expected");
        QTest::newRow("full locale") << QStringLiteral("pt_BR") << QStringLiteral("Brasil");
        QTest::newRow("language only") << QStringLiteral("pt_PT") << QStringLiteral("Portugal");
        QTest::newRow("untranslated") << QStringLiteral("fr_FR") << QStringLiteral("English");
        // An empty translation is no translation: it must not hide the
        // English name, which would make the whole module invalid in that
        // locale only.
        QTest::newRow("empty translation") << QStringLiteral("de_DE") << QStringLiteral("English");
        // So is one of the wrong type.
        QTest::newRow("translation not a string") << QStringLiteral("es_ES") << QStringLiteral("English");
    }

    void picksTheBestTranslation()
    {
        QFETCH(QString, locale);
        QFETCH(QString, expected);
        QJsonObject object;
        QVERIFY(json(R"({ "Id": "m", "Name": "English", "Name[pt]": "Portugal", "Name[pt_BR]": "Brasil",
                          "Name[de]": "", "Name[es]": 7, "Pages": [ { "Id": "p", "Name": "P" } ] })",
                     &object));
        QStringList errors;
        const FacetModuleMetadata metadata = FacetModuleMetadata::parse(object, QLocale(locale), &errors);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QLatin1Char('\n'))));
        QCOMPARE(metadata.name, expected);
    }

    void fallsBackToTheLanguageForEveryLocalizedKey()
    {
        // A regional locale with no regional translation gets the
        // language's, at module and page level alike.
        QJsonObject object;
        QVERIFY(json(R"({ "Id": "m", "Name": "English", "Name[fr]": "Français",
                          "Pages": [ { "Id": "p", "Name": "P", "Name[fr]": "Page", "Keywords[fr]": ["clé"] } ] })",
                     &object));
        const QLocale locale(QLocale::French, QLocale::Switzerland);
        QStringList errors;
        const FacetModuleMetadata metadata = FacetModuleMetadata::parse(object, locale, &errors);
        QVERIFY(errors.isEmpty());
        QCOMPARE(metadata.name, QStringLiteral("Français"));
        QCOMPARE(metadata.pages.first().name, QStringLiteral("Page"));
        QCOMPARE(metadata.pages.first().keywords, QStringList{QStringLiteral("clé")});
    }

    void ordersParentsFirstAndKeepsSiblingOrder()
    {
        QJsonObject object;
        QVERIFY(json(R"({
            "Id": "m", "Name": "M", "Pages": [
                { "Id": "a/b/c", "Name": "C", "Parent": "a/b" },
                { "Id": "a/b", "Name": "B", "Parent": "a" },
                { "Id": "z", "Name": "Z" },
                { "Id": "a", "Name": "A" } ] })",
                     &object));
        QStringList errors;
        const FacetModuleMetadata metadata = FacetModuleMetadata::parse(object, QLocale::c(), &errors);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QLatin1Char('\n'))));
        QStringList order;
        for (const FacetPageMetadata& page : metadata.pages) {
            order.append(page.id);
        }
        // z was declared before a, so it stays first among the top-level
        // pages; a's subtree follows a.
        QCOMPARE(
            order,
            (QStringList{QStringLiteral("z"), QStringLiteral("a"), QStringLiteral("a/b"), QStringLiteral("a/b/c")}));
    }

    void placesALongChainWithoutRecursion()
    {
        QString text = QStringLiteral(R"({ "Id": "m", "Name": "M", "Pages": [ { "Id": "p0", "Name": "P" })");
        for (int i = 1; i < 5000; ++i) {
            text += QStringLiteral(R"(, { "Id": "p%1", "Name": "P", "Parent": "p%2" })").arg(i).arg(i - 1);
        }
        text += QStringLiteral(" ] }");
        QJsonObject object;
        QVERIFY(json(text.toUtf8().constData(), &object));
        QStringList errors;
        const FacetModuleMetadata metadata = FacetModuleMetadata::parse(object, QLocale::c(), &errors);
        QVERIFY(errors.isEmpty());
        QCOMPARE(metadata.pages.size(), 5000);
        QCOMPARE(metadata.pages.last().id, QStringLiteral("p4999"));
    }

    void acceptsACrossModuleParent()
    {
        QJsonObject object;
        QVERIFY(json(R"({ "Id": "m", "Name": "M",
            "Pages": [ { "Id": "p", "Name": "P", "Parent": "placement:snapping/behavior" } ] })",
                     &object));
        QStringList errors;
        FacetModuleMetadata::parse(object, QLocale::c(), &errors);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QLatin1Char('\n'))));
    }

    void warnsAboutUnknownKeys()
    {
        QJsonObject object;
        QVERIFY(json(R"({ "Id": "m", "Name": "M", "Name[de]": "M", "Extensions": [],
            "Categories": [ { "Id": "c", "Name": "C", "Colour": "red" } ],
            "Pages": [ { "Id": "p", "Name": "P", "Parnet": "q" } ] })",
                     &object));
        QStringList errors;
        QStringList warnings;
        FacetModuleMetadata::parse(object, QLocale::c(), &errors, &warnings);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QLatin1Char('\n'))));
        const QString all = warnings.join(QLatin1Char('\n'));
        QCOMPARE(warnings.size(), 3);
        QVERIFY2(all.contains(QStringLiteral("\"Extensions\"")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("\"Colour\"")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("\"Parnet\"")), qPrintable(all));
    }

    void parsesExtensionPointsAndExtensions()
    {
        QStringList errors;
        const FacetModuleMetadata metadata = FacetModuleMetadata::parse(json(R"({
            "Id": "m", "Name": "M",
            "Pages": [ { "Id": "p", "Name": "P", "Anchors": ["speed", "size"] } ],
            "ExtensionPoints": [ { "Page": "p", "Id": "panel", "Version": 3 } ],
            "Extensions": [ { "Id": "e", "Target": "other:page", "Slot": "after:x", "TargetVersion": 2,
                              "Name": "E", "Name[de]": "Ee", "Keywords": ["k"], "Order": 5 } ] })"),
                                                                        QLocale(QStringLiteral("de_DE")), &errors);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QLatin1Char('\n'))));
        QCOMPARE(metadata.page(QStringLiteral("p"))->anchors,
                 (QStringList{QStringLiteral("speed"), QStringLiteral("size")}));
        QCOMPARE(metadata.extensionPoints.size(), 1);
        QCOMPARE(metadata.extensionPoints.first().version, 3);
        const FacetExtensionMetadata* const extension = metadata.extension(QStringLiteral("e"));
        QVERIFY(extension);
        QCOMPARE(extension->target, QStringLiteral("other:page"));
        QCOMPARE(extension->slot, QStringLiteral("after:x"));
        QCOMPARE(extension->targetVersion, 2);
        QCOMPARE(extension->name, QStringLiteral("Ee"));
        QCOMPARE(extension->keywords, QStringList{QStringLiteral("k")});
        QCOMPARE(extension->order, 5);
        QVERIFY(!metadata.extension(QStringLiteral("nope")));
    }

    void offersSlotsAtTheirVersion_data()
    {
        QTest::addColumn<QString>("page");
        QTest::addColumn<QString>("slot");
        QTest::addColumn<int>("version");
        QTest::newRow("top") << QStringLiteral("p") << QStringLiteral("top") << 4;
        QTest::newRow("bottom") << QStringLiteral("p") << QStringLiteral("bottom") << 4;
        QTest::newRow("before an anchor") << QStringLiteral("p") << QStringLiteral("before:speed") << 4;
        QTest::newRow("after an anchor") << QStringLiteral("p") << QStringLiteral("after:speed") << 4;
        QTest::newRow("unknown anchor") << QStringLiteral("p") << QStringLiteral("after:size") << 0;
        QTest::newRow("named point") << QStringLiteral("p") << QStringLiteral("panel") << 2;
        QTest::newRow("anchors is not a slot") << QStringLiteral("p") << QStringLiteral("anchors") << 0;
        QTest::newRow("unknown point") << QStringLiteral("p") << QStringLiteral("other") << 0;
        QTest::newRow("default anchors version") << QStringLiteral("q") << QStringLiteral("top") << 1;
        QTest::newRow("point on another page") << QStringLiteral("q") << QStringLiteral("panel") << 0;
        QTest::newRow("unknown page") << QStringLiteral("z") << QStringLiteral("top") << 0;
    }

    void offersSlotsAtTheirVersion()
    {
        QFETCH(QString, page);
        QFETCH(QString, slot);
        QFETCH(int, version);
        QStringList errors;
        const FacetModuleMetadata metadata = FacetModuleMetadata::parse(json(R"({
            "Id": "m", "Name": "M",
            "Pages": [ { "Id": "p", "Name": "P", "Anchors": ["speed"] }, { "Id": "q", "Name": "Q" } ],
            "ExtensionPoints": [ { "Page": "p", "Id": "anchors", "Version": 4 },
                                 { "Page": "p", "Id": "panel", "Version": 2 } ] })"),
                                                                        QLocale::c(), &errors);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QLatin1Char('\n'))));
        QCOMPARE(metadata.slotVersion(page, slot), version);
    }

    void reportsEveryProblem_data()
    {
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<QString>("expected");
        QTest::newRow("no id") << QByteArray(R"({ "Name": "M" })") << QStringLiteral("\"Id\"");
        QTest::newRow("bad id") << QByteArray(R"({ "Id": "a:b", "Name": "M" })") << QStringLiteral("\"Id\"");
        QTest::newRow("no name") << QByteArray(R"({ "Id": "m" })") << QStringLiteral("\"Name\" is missing");
        QTest::newRow("bad category") << QByteArray(R"({ "Id": "m", "Name": "M", "Category": "Bad Cat" })")
                                      << QStringLiteral("\"Category\"");
        QTest::newRow("own parent") << QByteArray(R"({ "Id": "m", "Name": "M", "Parent": "m" })")
                                    << QStringLiteral("names the module itself");
        QTest::newRow("page with colon") << QByteArray(
            R"({ "Id": "m", "Name": "M", "Pages": [ { "Id": "a:b", "Name": "X" } ] })")
                                         << QStringLiteral("page id a:b");
        QTest::newRow("page without name") << QByteArray(R"({ "Id": "m", "Name": "M", "Pages": [ { "Id": "a" } ] })")
                                           << QStringLiteral("page a has no \"Name\"");
        QTest::newRow("duplicate page") << QByteArray(
            R"({ "Id": "m", "Name": "M", "Pages": [ { "Id": "a", "Name": "A" }, { "Id": "a", "Name": "B" } ] })")
                                        << QStringLiteral("declared twice");
        QTest::newRow("unknown local parent")
            << QByteArray(R"({ "Id": "m", "Name": "M", "Pages": [ { "Id": "a", "Name": "A", "Parent": "x" } ] })")
            << QStringLiteral("does not declare");
        QTest::newRow("malformed cross parent")
            << QByteArray(R"({ "Id": "m", "Name": "M", "Pages": [ { "Id": "a", "Name": "A", "Parent": ":x" } ] })")
            << QStringLiteral("<module>:<page>");
        QTest::newRow("cycle") << QByteArray(R"({ "Id": "m", "Name": "M", "Pages": [
                   { "Id": "a", "Name": "A", "Parent": "b" }, { "Id": "b", "Name": "B", "Parent": "a" } ] })")
                               << QStringLiteral("its own ancestor");
        QTest::newRow("category without name")
            << QByteArray(R"({ "Id": "m", "Name": "M", "Categories": [ { "Id": "c" } ] })")
            << QStringLiteral("category c has no \"Name\"");

        QTest::newRow("point on an undeclared page")
            << QByteArray(R"({ "Id": "m", "Name": "M", "ExtensionPoints": [ { "Page": "x", "Id": "p" } ] })")
            << QStringLiteral("which the module does not declare");
        QTest::newRow("point named top") << QByteArray(R"({ "Id": "m", "Name": "M",
                   "Pages": [ { "Id": "a", "Name": "A" } ], "ExtensionPoints": [ { "Page": "a", "Id": "top" } ] })")
                                         << QStringLiteral("not be top or bottom");
        QTest::newRow("point version zero") << QByteArray(R"({ "Id": "m", "Name": "M",
                   "Pages": [ { "Id": "a", "Name": "A" } ],
                   "ExtensionPoints": [ { "Page": "a", "Id": "p", "Version": 0 } ] })")
                                            << QStringLiteral("which is below 1");
        QTest::newRow("point declared twice") << QByteArray(R"({ "Id": "m", "Name": "M",
                   "Pages": [ { "Id": "a", "Name": "A" } ],
                   "ExtensionPoints": [ { "Page": "a", "Id": "p" }, { "Page": "a", "Id": "p" } ] })")
                                              << QStringLiteral("extension point p is declared twice");
        QTest::newRow("extension without id") << QByteArray(
            R"({ "Id": "m", "Name": "M", "Extensions": [ { "Target": "o:p", "Slot": "top", "Name": "E" } ] })")
                                              << QStringLiteral("extension id  must match");
        QTest::newRow("extension declared twice") << QByteArray(R"({ "Id": "m", "Name": "M", "Extensions": [
                   { "Id": "e", "Target": "o:p", "Slot": "top", "Name": "E" },
                   { "Id": "e", "Target": "o:p", "Slot": "top", "Name": "E" } ] })")
                                                  << QStringLiteral("extension e is declared twice");
        QTest::newRow("extension with a local target") << QByteArray(R"({ "Id": "m", "Name": "M",
                   "Extensions": [ { "Id": "e", "Target": "p", "Slot": "top", "Name": "E" } ] })")
                                                       << QStringLiteral("which is not <module>:<page>");
        QTest::newRow("extension on its own module") << QByteArray(R"({ "Id": "m", "Name": "M",
                   "Extensions": [ { "Id": "e", "Target": "m:p", "Slot": "top", "Name": "E" } ] })")
                                                     << QStringLiteral("targets its own module");
        QTest::newRow("extension with a bad slot") << QByteArray(R"({ "Id": "m", "Name": "M",
                   "Extensions": [ { "Id": "e", "Target": "o:p", "Slot": "after:", "Name": "E" } ] })")
                                                   << QStringLiteral("has slot after:");
        QTest::newRow("extension target version zero") << QByteArray(R"({ "Id": "m", "Name": "M",
                   "Extensions": [ { "Id": "e", "Target": "o:p", "Slot": "top", "TargetVersion": 0, "Name": "E" } ] })")
                                                       << QStringLiteral("TargetVersion 0");
        QTest::newRow("extension without name") << QByteArray(R"({ "Id": "m", "Name": "M",
                   "Extensions": [ { "Id": "e", "Target": "o:p", "Slot": "top" } ] })")
                                                << QStringLiteral("extension e has no \"Name\"");
    }

    void reportsEveryProblem()
    {
        QFETCH(QByteArray, text);
        QFETCH(QString, expected);
        QJsonObject object;
        QVERIFY(json(text.constData(), &object));
        QStringList errors;
        FacetModuleMetadata::parse(object, QLocale::c(), &errors);
        QVERIFY2(errors.join(QLatin1Char('\n')).contains(expected), qPrintable(errors.join(QLatin1Char('\n'))));
    }

    void reportsEveryProblemAtOnce()
    {
        // Problems accumulate: one parse names all of them.
        QJsonObject object;
        QVERIFY(json(R"({ "Id": "a:b", "Category": "Bad Cat",
                          "Pages": [ { "Id": "x", "Name": "X", "Parent": "y" } ] })",
                     &object));
        QStringList errors;
        FacetModuleMetadata::parse(object, QLocale::c(), &errors);
        const QString all = errors.join(QLatin1Char('\n'));
        QCOMPARE(errors.size(), 4);
        QVERIFY2(all.contains(QStringLiteral("\"Id\" must")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("\"Name\" is missing")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("\"Category\" Bad Cat")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("does not declare")), qPrintable(all));
    }
};

QTEST_GUILESS_MAIN(TestFacetModuleMetadata)
#include "test_facet_module_metadata.moc"
