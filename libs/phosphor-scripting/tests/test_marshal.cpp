// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <PhosphorScripting/LuauEngine.h>

#include <QTest>

using PhosphorScripting::LuauEngine;

class TestMarshal : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void bytesBecomeABufferWithEveryByte()
    {
        LuauEngine engine;
        QVERIFY(engine.init());
        engine.sandbox();
        QString error;
        const int module = engine.loadModule(QStringLiteral("bytes"), R"(
return {
    describe = function(b)
        if type(b) ~= "buffer" then return type(b) end
        local out = {}
        for i = 0, buffer.len(b) - 1 do
            out[#out + 1] = tostring(buffer.readu8(b, i))
        end
        return table.concat(out, ",")
    end,
}
)",
                                             &error);
        QVERIFY2(module >= 0, qPrintable(error));
        // A NUL and bytes that are not UTF-8 stay as they are.
        const QByteArray bytes("\x00\xff\x80\x41", 4);
        auto out = engine.callModule(module, QStringLiteral("describe"), {QVariant(bytes)}, 0);
        QCOMPARE(out.status, LuauEngine::CallStatus::Ok);
        QCOMPARE(out.result.toString(), QStringLiteral("0,255,128,65"));
        // An empty array is an empty buffer, not nil.
        out = engine.callModule(module, QStringLiteral("describe"), {QVariant(QByteArray())}, 0);
        QCOMPARE(out.status, LuauEngine::CallStatus::Ok);
        QCOMPARE(out.result.toString(), QString());
        // Inside a table too.
        const int nested = engine.loadModule(QStringLiteral("nested"), R"(
return { len = function(t) return buffer.len(t.data.bytes) end }
)",
                                             &error);
        QVERIFY2(nested >= 0, qPrintable(error));
        const QVariantMap data{{QStringLiteral("bytes"), QByteArray(70000, 'x')}};
        out = engine.callModule(nested, QStringLiteral("len"), {QVariantMap{{QStringLiteral("data"), data}}}, 0);
        QCOMPARE(out.status, LuauEngine::CallStatus::Ok);
        QCOMPARE(out.result.toLongLong(), 70000);
    }
};

QTEST_GUILESS_MAIN(TestMarshal)
#include "test_marshal.moc"
