// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-font.h"

#include <QFont>
#include <QFontDatabase>
#include <QFontInfo>

using namespace Qt::StringLiterals;

namespace iput::test {

QString appFontFamily() {
    return QStringLiteral(IPUT_APP_FONT_FAMILY);
}

QString appFontProblem() {
    const auto family = appFontFamily();
    // Qt substitutes a fallback silently; the matched font must really be this family.
    if (QFontDatabase::hasFamily(family) && QFontInfo(QFont(family)).family() == family)
        return {};
    return u"%1 is not installed (package %2)"_s.arg(family, QStringLiteral(IPUT_APP_FONT_PACKAGE));
}

} // namespace iput::test
