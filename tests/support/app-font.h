// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace iput::test {

// The family Theme.fontFamily names, read from Theme.qml at configure time.
QString appFontFamily();

// Empty when the app font is installed and really used, else what is missing and its package.
// Text widths depend on the font, so layout tests and the cold-load require it.
QString appFontProblem();

} // namespace iput::test
