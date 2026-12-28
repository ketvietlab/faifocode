#pragma once

// Compares an engine answer to the paired device with a shared fixture: the same keys,
// recursively, with the same JSON types.

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QTest>

namespace {

// The fields that may be null in place of their value.
const QSet<QString> nullable{"now", "recommended", "pull_request_number", "owner_number"};
// An actor names a member with its number, or the user or the daemon with its role only.
const QSet<QString> actors{"raised_by", "actor"};

// The answer has the keys the fixture's object has, recursively, with the same JSON type.
void sameShape(const QJsonValue& actual, const QJsonValue& expected, const QString& path) {
    const QString key = path.section('.', -1).section('[', 0, 0);
    if (expected.isNull() || (actual.isNull() && nullable.contains(key)))
        return;
    if (actors.contains(key)) {
        QVERIFY2(actual.toObject().value("role").isString(), qPrintable(path));
        return;
    }
    QVERIFY2(actual.type() == expected.type() || (expected.isDouble() && actual.isDouble()),
             qPrintable(path + ": " + QString::number(actual.type()) + " for " +
                        QString::number(expected.type())));
    if (expected.isObject()) {
        const QJsonObject want = expected.toObject();
        const QJsonObject have = actual.toObject();
        const QStringList wantList = want.keys();
        const QStringList haveList = have.keys();
        const QSet<QString> wantKeys(wantList.cbegin(), wantList.cend());
        const QSet<QString> haveKeys(haveList.cbegin(), haveList.cend());
        QVERIFY2(wantKeys == haveKeys,
                 qPrintable(path + ": " + QStringList(haveKeys.values()).join(',') + " for " +
                            QStringList(wantKeys.values()).join(',')));
        for (const QString& key : want.keys())
            sameShape(have.value(key), want.value(key), path + "." + key);
    } else if (expected.isArray() && !expected.toArray().isEmpty() && !actual.toArray().isEmpty()) {
        sameShape(actual.toArray().first(), expected.toArray().first(), path + "[0]");
    }
}

} // namespace
