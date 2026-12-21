// SPDX-License-Identifier: GPL-3.0-or-later
#include "palette-data.h"
#include "settings-bridge.h"

#include <QJsonDocument>
#include <QtTest>

using namespace IPut::Client;
using namespace Qt::StringLiterals;

namespace {
const ColorEntry wheelDefault{u"#F7F9FB"_s, u"iPut White"_s, u"Default"_s};

QJsonObject shippedPalette() {
    return QJsonDocument::fromJson(QByteArray(iput::app::paletteJson)).object();
}

QList<PaletteColor> wheelPalette() {
    return paletteColors(shippedPalette(), AppearancePart::Wheel);
}

QList<ColorEntry> selected(const QList<ColorEntry> &row) {
    QList<ColorEntry> entries;
    for (const auto &entry : row)
        if (entry.selected)
            entries.append(entry);
    return entries;
}

QStringList labels(const QList<ColorEntry> &row) {
    QStringList names;
    for (const auto &entry : row)
        names.append(entry.label);
    return names;
}
} // namespace

class ColorRowTest final : public QObject {
    Q_OBJECT

private slots:
    void featuredColorsComeFromThePalette() {
        const auto row =
            colorRow(AppearancePart::Wheel, u"#F7F9FB"_s, wheelDefault, wheelPalette());
        QCOMPARE(labels(row), (QStringList{u"iPut White"_s, u"White"_s, u"Grey"_s, u"Black"_s,
                                           u"Blue Light"_s, u"Pink Light"_s}));
        const auto body = colorRow(AppearancePart::Body, u"#79C6EE"_s,
                                   {u"#79C6EE"_s, u"iPut Sky"_s, u"Default"_s},
                                   paletteColors(shippedPalette(), AppearancePart::Body));
        QCOMPARE(labels(body), (QStringList{u"iPut Sky"_s, u"Silver"_s, u"Black"_s,
                                            u"White Matte"_s, u"Blue Sky"_s, u"Pink Light"_s}));
        QCOMPARE(body.at(1).material, u"(Metal)"_s);
    }

    void defaultSelected() {
        const auto row =
            colorRow(AppearancePart::Wheel, u"#F7F9FB"_s, wheelDefault, wheelPalette());
        QCOMPARE(row.size(), 6);
        QCOMPARE(selected(row).size(), 1);
        QVERIFY(row.first().selected);
    }

    void featuredSelected() {
        const auto row =
            colorRow(AppearancePart::Wheel, u"#3CA6BB"_s, wheelDefault, wheelPalette());
        QCOMPARE(row.size(), 6);
        QCOMPARE(selected(row).size(), 1);
        QCOMPARE(selected(row).first().label, u"Blue Light"_s);
    }

    void paletteOnlyColorIsAppendedAndSelected() {
        const auto row =
            colorRow(AppearancePart::Wheel, u"#DA6C10"_s, wheelDefault, wheelPalette());
        QCOMPARE(row.size(), 7);
        QCOMPARE(row.last(), (ColorEntry{u"#DA6C10"_s, u"Orange"_s, u""_s, true}));
        QCOMPARE(selected(row).size(), 1);
    }

    void caseDifferingHexMatches() {
        const auto featured =
            colorRow(AppearancePart::Wheel, u"#3ca6bb"_s, wheelDefault, wheelPalette());
        QCOMPARE(featured.size(), 6);
        QCOMPARE(selected(featured).first().label, u"Blue Light"_s);
        const auto fallback =
            colorRow(AppearancePart::Wheel, u"#f7f9fb"_s, wheelDefault, wheelPalette());
        QVERIFY(fallback.first().selected);
        const auto palette =
            colorRow(AppearancePart::Wheel, u"#da6c10"_s, wheelDefault, wheelPalette());
        QCOMPARE(palette.last().label, u"Orange"_s);
        QVERIFY(sameColor(u"#abcdef"_s, u"#ABCDEF"_s));
        QVERIFY(!sameColor(u"not a color"_s, u"not a color"_s));
        QCOMPARE(normalizedColor(u"#abc"_s), u"#AABBCC"_s);
    }

    void arbitraryHexIsAppended() {
        const auto row =
            colorRow(AppearancePart::Wheel, u"#123456"_s, wheelDefault, wheelPalette());
        QCOMPARE(row.size(), 7);
        QCOMPARE(row.last(), (ColorEntry{u"#123456"_s, u"#123456"_s, {}, true}));
        QCOMPARE(selected(row).size(), 1);
    }

    void invalidCurrentSelectsDefault() {
        const auto row = colorRow(AppearancePart::Wheel, {}, wheelDefault, wheelPalette());
        QCOMPARE(row.size(), 6);
        QCOMPARE(selected(row).size(), 1);
        QVERIFY(row.first().selected);
    }

    void modelKeepsUnchangedRows() {
        ColorRowModel model;
        const auto row = [](const QString &current) {
            return colorRow(AppearancePart::Wheel, current, wheelDefault, wheelPalette()).mid(1);
        };
        model.setEntries(row(u"#F7F9FB"_s));
        QCOMPARE(model.rowCount(), 5);
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
        const auto selectedRole = model.roleNames().key("selected");
        model.setEntries(row(u"#ABABAB"_s));
        QCOMPARE(changed.size(), 1);
        QCOMPARE(changed.first().at(0).value<QModelIndex>().row(), 1);
        QVERIFY(model.data(model.index(1), selectedRole).toBool());
        model.setEntries(row(u"#DA6C10"_s));
        QCOMPARE(inserted.size(), 1);
        QCOMPARE(model.rowCount(), 6);
        QCOMPARE(model.data(model.index(5), model.roleNames().key("label")).toString(),
                 u"Orange"_s);
        model.setEntries(row(u"#123456"_s));
        QCOMPARE(removed.size(), 1);
        QCOMPARE(inserted.size(), 2);
        QCOMPARE(model.rowCount(), 6);
        QCOMPARE(reset.size(), 0);
    }
};

QTEST_GUILESS_MAIN(ColorRowTest)
#include "color-row-test.moc"
