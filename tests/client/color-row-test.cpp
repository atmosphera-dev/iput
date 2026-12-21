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

    static QList<ColorEntry> wheelRow(const QString &current) {
        return colorRow(AppearancePart::Wheel, current, wheelDefault, wheelPalette());
    }

private slots:
    void featuredColorsComeFromThePalette() {
        QCOMPARE(labels(wheelRow(u"#F7F9FB"_s)),
                 (QStringList{u"iPut White"_s, u"White"_s, u"Grey"_s, u"Black"_s, u"Blue Light"_s,
                              u"Pink Light"_s, u"More colors..."_s}));
        const auto body = colorRow(AppearancePart::Body, u"#79C6EE"_s,
                                   {u"#79C6EE"_s, u"iPut Sky"_s, u"Default"_s},
                                   paletteColors(shippedPalette(), AppearancePart::Body));
        QCOMPARE(labels(body),
                 (QStringList{u"iPut Sky"_s, u"Silver"_s, u"Black"_s, u"White Matte"_s,
                              u"Blue Sky"_s, u"Pink Light"_s, u"More colors..."_s}));
        QCOMPARE(body.at(1).material, u"(Metal)"_s);
    }

    void rowLengthIsConstant() {
        for (const auto &current :
             {u"#F7F9FB"_s, u"#3CA6BB"_s, u"#DA6C10"_s, u"#123456"_s, u"#da6c10"_s, QString()}) {
            const auto row = wheelRow(current);
            QCOMPARE(row.size(), 7);
            QCOMPARE(selected(row).size(), 1);
        }
    }

    void defaultSelected() {
        const auto row = wheelRow(u"#F7F9FB"_s);
        QVERIFY(row.first().selected);
        QCOMPARE(row.last(), (ColorEntry{{}, u"More colors..."_s, {}, false}));
    }

    void featuredSelected() {
        const auto row = wheelRow(u"#3CA6BB"_s);
        QCOMPARE(selected(row).first().label, u"Blue Light"_s);
        QVERIFY(!row.last().selected);
    }

    void paletteOnlyColorSelectsPaletteEntry() {
        const auto row = wheelRow(u"#DA6C10"_s);
        QCOMPARE(row.last(), (ColorEntry{u"#DA6C10"_s, u"Orange (from palette)"_s, {}, true}));
        const auto body = colorRow(AppearancePart::Body, u"#F46C08"_s,
                                   {u"#79C6EE"_s, u"iPut Sky"_s, u"Default"_s},
                                   paletteColors(shippedPalette(), AppearancePart::Body));
        QCOMPARE(body.last().label, u"Orange (Plastic) (from palette)"_s);
    }

    void caseDifferingHexMatches() {
        QCOMPARE(selected(wheelRow(u"#3ca6bb"_s)).first().label, u"Blue Light"_s);
        QVERIFY(wheelRow(u"#f7f9fb"_s).first().selected);
        QCOMPARE(wheelRow(u"#da6c10"_s).last(),
                 (ColorEntry{u"#DA6C10"_s, u"Orange (from palette)"_s, {}, true}));
        QVERIFY(sameColor(u"#abcdef"_s, u"#ABCDEF"_s));
        QVERIFY(!sameColor(u"not a color"_s, u"not a color"_s));
        QCOMPARE(normalizedColor(u"#abc"_s), u"#AABBCC"_s);
    }

    void arbitraryHexSelectsPaletteEntry() {
        QCOMPARE(wheelRow(u"#123456"_s).last(),
                 (ColorEntry{u"#123456"_s, u"#123456 (from palette)"_s, {}, true}));
    }

    void invalidCurrentSelectsDefault() {
        const auto row = wheelRow({});
        QVERIFY(row.first().selected);
        QVERIFY(!row.last().selected);
    }

    void modelKeepsUnchangedRows() {
        ColorRowModel model;
        const auto featured = [](const QString &current) {
            const auto row = wheelRow(current);
            return row.mid(1, row.size() - 2);
        };
        model.setEntries(featured(u"#F7F9FB"_s));
        QCOMPARE(model.rowCount(), 5);
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
        const auto selectedRole = model.roleNames().key("selected");
        model.setEntries(featured(u"#ABABAB"_s));
        QCOMPARE(changed.size(), 1);
        QCOMPARE(changed.first().at(0).value<QModelIndex>().row(), 1);
        QVERIFY(model.data(model.index(1), selectedRole).toBool());
        model.setEntries(featured(u"#DA6C10"_s));
        QCOMPARE(changed.size(), 2);
        QVERIFY(!model.data(model.index(1), selectedRole).toBool());
        auto replaced = featured(u"#DA6C10"_s);
        replaced.last() = {u"#123456"_s, u"Other"_s, {}};
        model.setEntries(replaced);
        QCOMPARE(removed.size(), 1);
        QCOMPARE(inserted.size(), 1);
        QCOMPARE(model.data(model.index(4), model.roleNames().key("label")).toString(), u"Other"_s);
        QCOMPARE(model.rowCount(), 5);
        QCOMPARE(reset.size(), 0);
    }
};

QTEST_GUILESS_MAIN(ColorRowTest)
#include "color-row-test.moc"
