// SPDX-License-Identifier: GPL-3.0-or-later
#include "content-types.h"

using namespace Qt::StringLiterals;

namespace IPut::Client {

const QList<ContentType> &ContentTypeRegistry::all() {
    // The first type is the library default.
    static const QList<ContentType> registry{
        {u"music"_s,
         u"music"_s,
         u"Music"_s,
         {u"playlists"_s, u"artists"_s, u"albums"_s, u"songs"_s, u"files"_s},
         {u"song"_s},
         {u"all"_s, u"music"_s, u"movies"_s}},
        {u"music-videos"_s,
         u"movie"_s,
         u"Music videos"_s,
         {u"playlists"_s, u"artists"_s, u"music-videos"_s, u"files"_s},
         {u"music-video"_s},
         {u"all"_s, u"music-videos"_s}}};
    return registry;
}

const ContentType *ContentTypeRegistry::find(const QString &id) {
    for (const auto &type : all())
        if (type.id == id)
            return &type;
    return nullptr;
}

QList<Choice> contentViews(const ContentType &type) {
    const auto &catalog = choices(ChoiceKind::MediaView);
    QList<Choice> result;
    for (const auto &view : type.views)
        result.append(catalog.at(choiceIndex(ChoiceKind::MediaView, view)));
    return result;
}

bool folderHoldsContentType(const ContentType &type, const QString &folderKind) {
    if (type.folderKinds.contains(folderKind))
        return true;
    // A catalogue that has not classified a folder does not narrow its scope.
    for (const auto &known : ContentTypeRegistry::all())
        if (known.folderKinds.contains(folderKind))
            return false;
    return true;
}

} // namespace IPut::Client
