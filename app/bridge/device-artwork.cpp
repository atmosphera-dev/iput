// SPDX-License-Identifier: GPL-3.0-or-later
#include "device-artwork.h"

#include <QFile>
#include <QList>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <utility>

using namespace Qt::StringLiterals;

namespace {
using DeviceArtworkSvg::Attributes;

void writeElement(QXmlStreamReader &reader, QXmlStreamWriter &writer, const Attributes &overrides) {
    writer.writeStartElement(reader.qualifiedName().toString());
    for (const auto &ns : reader.namespaceDeclarations())
        writer.writeNamespace(ns.namespaceUri().toString(), ns.prefix().toString());
    const auto id = reader.attributes().value(u"id").toString();
    auto replacements = overrides.value(id);
    for (const auto &attr : reader.attributes()) {
        const auto key = attr.qualifiedName().toString();
        const auto value =
            replacements.contains(key) ? replacements.take(key) : attr.value().toString();
        writer.writeAttribute(key, value);
    }
    for (auto it = replacements.cbegin(); it != replacements.cend(); ++it)
        writer.writeAttribute(it.key(), it.value());
}
} // namespace

// Qt Svg renders the inline SVG attributes, not the browser CSS variables.
// Keep the source artwork intact and override only the named elements of a copy.
QByteArray DeviceArtworkSvg::draw(const QByteArray &svg, const Attributes &overrides,
                                  const QString &skip, const QString &layer,
                                  const QString &viewBox) {
    QXmlStreamReader reader(svg);
    QByteArray image;
    QXmlStreamWriter writer(&image);
    if (!layer.isEmpty()) {
        writer.writeStartElement(u"svg"_s);
        writer.writeDefaultNamespace(u"http://www.w3.org/2000/svg"_s);
        writer.writeAttribute(u"viewBox"_s, viewBox);
    }
    int depth = 0;
    bool found = layer.isEmpty();
    QList<QString> ancestors;
    while (!reader.atEnd()) {
        switch (reader.readNext()) {
        case QXmlStreamReader::StartElement: {
            const auto id = reader.attributes().value(u"id");
            if (!layer.isEmpty() && depth == 0) {
                if (found)
                    break;
                if (id != layer) {
                    ancestors.append(reader.attributes().value(u"transform").toString());
                    break;
                }
            }
            if (reader.name() == u"style" || (!skip.isEmpty() && id == skip)) {
                reader.skipCurrentElement();
                break;
            }
            if (!found) {
                found = true;
                // Keep the selected layer in its donor coordinate system.
                for (const auto &transform : std::as_const(ancestors)) {
                    if (!transform.isEmpty()) {
                        writer.writeStartElement(u"g"_s);
                        writer.writeAttribute(u"transform"_s, transform);
                    }
                }
            }
            writeElement(reader, writer, overrides);
            ++depth;
            break;
        }
        case QXmlStreamReader::EndElement:
            if (!found) {
                ancestors.removeLast();
            } else if (depth > 0) {
                writer.writeEndElement();
                if (--depth == 0 && !layer.isEmpty()) {
                    for (const auto &transform : std::as_const(ancestors)) {
                        if (!transform.isEmpty())
                            writer.writeEndElement();
                    }
                    writer.writeEndElement();
                }
            }
            break;
        case QXmlStreamReader::Characters:
            if (depth > 0 && !reader.isWhitespace())
                writer.writeCharacters(reader.text().toString());
            break;
        default:
            break;
        }
    }
    return !found || reader.hasError() ? QByteArray{} : image;
}

namespace {
QUrl svgImage(const QString &fileName, const Attributes &overrides, const QString &skip = {},
              const QString &layer = {}, const QString &viewBox = {}) {
    QFile file(u":/iput/assets/"_s + fileName + u".svg"_s);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const auto image = DeviceArtworkSvg::draw(file.readAll(), overrides, skip, layer, viewBox);
    if (image.isEmpty())
        return {};
    return QUrl(u"data:image/svg+xml;base64,"_s + QString::fromLatin1(image.toBase64()));
}

void recolor(Attributes &attributes, const QString &id, const QColor &color,
             const QString &attribute = u"fill"_s) {
    if (color.isValid())
        attributes[id].insert(attribute, color.name());
}
} // namespace

QUrl DeviceArtwork::frame(const QString &artwork, const QColor &body, const QColor &wheel,
                          const QColor &connector) const {
    Attributes colors;
    for (const auto &id : {u"ipod-bezel"_s, u"ipod-faceplate"_s, u"center-button"_s})
        recolor(colors, id, body);
    recolor(colors, u"click-wheel"_s, wheel);
    if (artwork == u"lit"_s)
        return svgImage(u"ipod_top_screen_arrow"_s, colors, u"screen-arrow"_s);
    if (artwork == u"off"_s)
        return svgImage(u"ipod_top_2-5D"_s, colors);
    if (artwork == u"unplugged"_s) {
        recolor(colors, u"arrow"_s, connector, u"stroke"_s);
        recolor(colors, u"connector"_s, connector);
        return svgImage(u"ipod_bottom_unplugged"_s, colors);
    }
    return {};
}

QUrl DeviceArtwork::battery(int percent, const QColor &ink) const {
    Attributes colors;
    recolor(colors, u"battery-body"_s, ink, u"stroke"_s);
    recolor(colors, u"battery-cap"_s, ink);
    recolor(colors, u"battery-fill"_s, ink);
    if (percent > 0)
        colors[u"battery-fill"_s][u"width"_s] = QString::number(442.0 * percent / 100);
    return svgImage(u"ipod_top_screen_battery"_s, colors,
                    percent > 0 ? QString{} : u"battery-fill"_s, u"screen-battery"_s,
                    u"721 495 606 286"_s);
}

QUrl DeviceArtwork::syncArrows(const QColor &ink) const {
    Attributes colors;
    recolor(colors, u"sync-arrow-top"_s, ink);
    recolor(colors, u"sync-arrow-bottom"_s, ink);
    return svgImage(u"ipod_top_screen_sync"_s, colors, {}, u"screen-sync"_s, u"761 541 526 526"_s);
}

// The lit frame's upload arrow, flipped about its own center line: iPod to computer.
QUrl DeviceArtwork::backupArrow(const QColor &ink) const {
    Attributes colors;
    recolor(colors, u"screen-arrow"_s, ink);
    colors[u"screen-arrow"_s].insert(u"transform"_s, u"matrix(1 0 0 -1 0 1594)"_s);
    return svgImage(u"ipod_top_screen_arrow"_s, colors, {}, u"screen-arrow"_s,
                    u"770 489 508 616"_s);
}

QUrl DeviceArtwork::miniature(const QColor &body, const QColor &wheel, const QColor &screen) const {
    Attributes colors;
    recolor(colors, u"ipod-body"_s, body);
    recolor(colors, u"center-button"_s, body);
    recolor(colors, u"click-wheel"_s, wheel);
    recolor(colors, u"ipod-screen"_s, screen);
    return svgImage(u"full_body_off"_s, colors);
}
