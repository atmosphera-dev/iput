// SPDX-License-Identifier: GPL-3.0-or-later
#include "item-handles.h"

using namespace Qt::StringLiterals;

namespace IPut::Client {

namespace {
struct FieldEscape {
    QChar character, code;
};
constexpr FieldEscape fieldEscapes[]{{u'\\', u'\\'}, {u'\t', u't'}, {u'\n', u'n'}, {u'\r', u'r'}};
} // namespace

QString escapeField(QStringView text) {
    QString result;
    result.reserve(text.size());
    for (const auto ch : text) {
        bool escaped = false;
        for (const auto &entry : fieldEscapes) {
            if (ch == entry.character) {
                result += u'\\';
                result += entry.code;
                escaped = true;
                break;
            }
        }
        if (!escaped)
            result += ch;
    }
    return result;
}

std::optional<QString> unescapeField(QStringView text) {
    QString result;
    result.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] != u'\\') {
            result += text[i];
            continue;
        }
        if (++i == text.size())
            return std::nullopt;
        bool decoded = false;
        for (const auto &entry : fieldEscapes) {
            if (text[i] == entry.code) {
                result += entry.character;
                decoded = true;
                break;
            }
        }
        if (!decoded)
            return std::nullopt;
    }
    return result;
}

QString ItemHandle::text() const {
    return kind + u':' + id;
}

QString itemViewForKind(const QString &kind) {
    if (kind == u"song" || kind == u"music-video" || kind == u"album" || kind == u"artist" ||
        kind == u"playlist" || kind == u"folder")
        return kind + u's';
    return {};
}

std::optional<ItemHandle> parseItemHandle(const QString &text) {
    const auto separator = text.indexOf(u':');
    if (separator <= 0 || separator == text.size() - 1 || text.contains(u'\0'))
        return std::nullopt;
    ItemHandle handle{text.left(separator), text.mid(separator + 1)};
    return itemViewForKind(handle.kind).isEmpty() ? std::nullopt : std::optional(handle);
}

QList<const Item *> resolveHandles(const QList<ItemHandle> &handles, const QList<Item> &rows) {
    QMap<std::pair<QString, QString>, const Item *> index;
    for (const auto &row : rows)
        index.insert({row.kind, row.id}, &row);
    QList<const Item *> result;
    result.reserve(handles.size());
    for (const auto &handle : handles)
        result.append(index.value({handle.kind, handle.id}));
    return result;
}

} // namespace IPut::Client
