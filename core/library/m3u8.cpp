// SPDX-License-Identifier: GPL-3.0-or-later
#include "library/m3u8.h"

#include <QDir>
#include <QRegularExpression>
#include <QStringConverter>
#include <QUrl>

namespace iput::core {
namespace {

using namespace Qt::StringLiterals;

bool isSingleLine(const QString &text) {
    return text.isValidUtf16() && !text.contains(u'\0') && !text.contains(u'\r') &&
           !text.contains(u'\n');
}

QString resolveLocalPath(const QString &line, const QString &directory) {
    if (line.startsWith(u'/'))
        return line;
    if (line.startsWith(u"\\\\"_s))
        return {};

    static const QRegularExpression scheme(u"\\A[A-Za-z][A-Za-z0-9+.-]*:"_s);
    if (scheme.match(line).hasMatch()) {
        const QUrl url = QUrl::fromEncoded(line.toUtf8(), QUrl::StrictMode);
        if (!url.isValid() || !url.isLocalFile() || url.hasQuery() || url.hasFragment())
            return {};
        const QString authority = url.authority();
        if (!authority.isEmpty() && authority.compare(u"localhost"_s, Qt::CaseInsensitive) != 0)
            return {};
        const QByteArray pathBytes =
            QByteArray::fromPercentEncoding(url.path(QUrl::FullyEncoded).toLatin1());
        QStringDecoder decode(QStringConverter::Utf8, QStringConverter::Flag::Stateless);
        const QString path = decode(pathBytes);
        if (decode.hasError() || !path.startsWith(u'/') || path.contains(u'\0'))
            return {};
        return path;
    }

    return directory.endsWith(u'/') ? directory + line : directory + u'/' + line;
}

std::optional<PlaylistHint> parseHint(const QString &line) {
    constexpr qsizetype prefixLength = 8; // "#EXTINF:"
    const qsizetype comma = line.indexOf(u',', prefixLength);
    if (comma < 0)
        return std::nullopt;
    bool ok = false;
    const qint64 seconds = line.mid(prefixLength, comma - prefixLength).toLongLong(&ok);
    return PlaylistHint{ok ? std::optional<qint64>(seconds) : std::nullopt, line.mid(comma + 1)};
}

} // namespace

PlaylistEntryClass classifyPlaylistEntry(PlaylistEntryEvidence evidence) {
    switch (evidence) {
    case PlaylistEntryEvidence::ReadableMember:
        return PlaylistEntryClass::Member;
    case PlaylistEntryEvidence::Unsupported:
        return PlaylistEntryClass::Skipped;
    case PlaylistEntryEvidence::Unreadable:
    case PlaylistEntryEvidence::Unavailable:
        return PlaylistEntryClass::Uncertain;
    }
    Q_UNREACHABLE_RETURN(PlaylistEntryClass::Uncertain);
}

PlaylistEntryEvidence playlistIssueEvidence(PlaylistIssueKind issue) {
    return issue == PlaylistIssueKind::InvalidText || issue == PlaylistIssueKind::InvalidBase
               ? PlaylistEntryEvidence::Unreadable
               : PlaylistEntryEvidence::Unsupported;
}

BoundedRead readPlaylistBytes(const QString &path) {
    return readBounded(path, InputBudget::playlist);
}

PlaylistReadResult parseM3u8(const QByteArray &utf8, const QString &playlistDirectory) {
    PlaylistReadResult result;
    if (!playlistDirectory.startsWith(u'/') || playlistDirectory.contains(u'\0')) {
        result.issues.append({PlaylistIssueKind::InvalidBase, 0, playlistDirectory});
        return result;
    }

    const QList<QByteArray> lines =
        (utf8.startsWith("\xef\xbb\xbf") ? utf8.mid(3) : utf8).split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (lines.at(i).startsWith("#EXT-X-")) {
            result.issues.append({PlaylistIssueKind::Hls, i + 1, {}});
            return result;
        }
    }

    std::optional<PlaylistHint> hint;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        QByteArray raw = lines.at(i);
        if (i + 1 < lines.size() && raw.endsWith('\r'))
            raw.chop(1);
        QStringDecoder decode(QStringConverter::Utf8,
                              QStringConverter::Flag::Stateless |
                                  QStringConverter::Flag::ConvertInitialBom);
        const QString line = decode(raw);
        if (decode.hasError() || !isSingleLine(line)) {
            result.issues.append({PlaylistIssueKind::InvalidText, i + 1, {}});
            hint.reset();
        } else if (line.startsWith(u"#EXTINF:"_s)) {
            hint = parseHint(line);
        } else if (!line.isEmpty() && !line.startsWith(u'#')) {
            const QString path = resolveLocalPath(line, playlistDirectory);
            if (path.isEmpty())
                result.issues.append({PlaylistIssueKind::UnsupportedPath, i + 1, line});
            else
                result.entries.append({line, path, hint, i + 1});
            hint.reset();
        }
    }
    return result;
}

QByteArray replaceM3u8Path(const QByteArray &utf8, const QString &directory, const QString &oldPath,
                           const QString &newPath) {
    const auto parsed = parseM3u8(utf8, directory);
    if (!isLocalPlaylist(parsed))
        return utf8;
    auto lines = utf8.split('\n');
    const auto replacement = QDir(directory).relativeFilePath(newPath).toUtf8();
    for (const auto &entry : parsed.entries) {
        if (QDir::cleanPath(entry.localPath) != oldPath)
            continue;
        auto &line = lines[entry.line - 1];
        const auto bom =
            entry.line == 1 && line.startsWith("\xef\xbb\xbf") ? line.first(3) : QByteArray();
        const auto ending = line.endsWith('\r') ? QByteArray("\r") : QByteArray();
        line = bom + replacement + ending;
    }
    return lines.join('\n');
}

bool isLocalPlaylist(const PlaylistReadResult &result) {
    for (const auto &issue : result.issues) {
        if (issue.kind == PlaylistIssueKind::Hls)
            return false;
    }
    return true;
}

std::optional<QByteArray> writeM3u8(const QList<PlaylistEntry> &entries) {
    QByteArray utf8("#EXTM3U\n");
    for (const PlaylistEntry &entry : entries) {
        QString spelling = entry.spelling;
        if (spelling.isEmpty() || !isSingleLine(spelling))
            return std::nullopt;
        if (spelling.startsWith(u'#'))
            spelling.prepend(u"./"_s);
        if (resolveLocalPath(spelling, u"/"_s).isEmpty())
            return std::nullopt;

        if (entry.hint) {
            if (!isSingleLine(entry.hint->title))
                return std::nullopt;
            utf8 += "#EXTINF:";
            utf8 += QByteArray::number(entry.hint->seconds.value_or(-1));
            utf8 += ',';
            utf8 += entry.hint->title.toUtf8();
            utf8 += '\n';
        }
        utf8 += spelling.toUtf8();
        utf8 += '\n';
    }
    return utf8;
}

} // namespace iput::core
