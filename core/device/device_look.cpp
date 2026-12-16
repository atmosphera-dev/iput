// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/device_look.h"

namespace iput::core {

DeviceLook defaultLook(QStringView modelNum, QStringView serial) {
    using namespace Qt::StringLiterals;
    QString model = modelNum.trimmed().toString().toUpper();
    if (serial.trimmed().endsWith(u"9ZS", Qt::CaseInsensitive))
        model = u"C293"_s;
    else if (serial.trimmed().endsWith(u"9ZU", Qt::CaseInsensitive))
        model = u"C297"_s;
    else if (model.startsWith(u"XM"_s))
        model.remove(0, 2);
    else if (model.startsWith(u'M'))
        model.remove(0, 1);

    if (model == u"C293"_s)
        return {u"#C1BDC0"_s, u"#D1D1D4"_s};
    if (model == u"C297"_s)
        return {u"#141316"_s, u"#161435"_s};
    return {u"#79C6EE"_s, u"#F7F9FB"_s};
}

QString centerButtonColor(const DeviceLook &look) {
    return look.bodyColor;
}

QString accentColor(const DeviceLook &look) {
    return look.accent == AccentChoice::Wheel ? look.wheelColor : look.bodyColor;
}

} // namespace iput::core
