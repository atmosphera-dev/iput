// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/ipod_preferences.h"
#include "io/bounded-read.h"

#include <QDir>
#include <QFile>
#include <QtEndian>
#include <cerrno>
#include <iterator>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace iput::core {
namespace {
using namespace Qt::StringLiterals;
constexpr qsizetype preferencesLimit = 2960;

// City IDs are format facts from libgpod's itdb_tzinfo_data.h. This is our
// ID-indexed list of display names, not a timezone conversion table.
constexpr QLatin1StringView preferenceCities[] = {
    ""_L1,                 // 00: unknown
    "California"_L1,       // 01
    "Chicago"_L1,          // 02
    "Honolulu"_L1,         // 03
    "Anchorage"_L1,        // 04
    "Cupertino"_L1,        // 05
    "Los Angeles"_L1,      // 06
    "Portland"_L1,         // 07
    "San Diego"_L1,        // 08
    "San Francisco"_L1,    // 09
    "Seattle"_L1,          // 0a
    "Vancouver"_L1,        // 0b
    "Calgary"_L1,          // 0c
    "Denver"_L1,           // 0d
    "Phoenix"_L1,          // 0e
    "Salt Lake City"_L1,   // 0f
    "Austin"_L1,           // 10
    "Dallas"_L1,           // 11
    "Guatemala City"_L1,   // 12
    "Managua"_L1,          // 13
    "Memphis"_L1,          // 14
    "Mexico City"_L1,      // 15
    "Minneapolis"_L1,      // 16
    "Regina"_L1,           // 17
    "San Jose"_L1,         // 18
    "San Salvador"_L1,     // 19
    "St. Louis"_L1,        // 1a
    "Tegucigalpa"_L1,      // 1b
    "Winnipeg"_L1,         // 1c
    "Atlanta"_L1,          // 1d
    "Bogota"_L1,           // 1e
    "Boston"_L1,           // 1f
    "Columbus"_L1,         // 20
    "Detroit"_L1,          // 21
    "Havana"_L1,           // 22
    "Indianapolis"_L1,     // 23
    "Knoxville"_L1,        // 24
    "Lima"_L1,             // 25
    "Manchester"_L1,       // 26
    "Miami"_L1,            // 27
    "Montreal"_L1,         // 28
    "New York"_L1,         // 29
    "Ottawa"_L1,           // 2a
    "Panama"_L1,           // 2b
    "Philadelphia"_L1,     // 2c
    "Port-au-Prince"_L1,   // 2d
    "Quito"_L1,            // 2e
    "Toronto"_L1,          // 2f
    "Washington, DC"_L1,   // 30
    "Asuncion"_L1,         // 31
    "Caracas"_L1,          // 32
    "Georgetown"_L1,       // 33
    "Halifax"_L1,          // 34
    "La Paz"_L1,           // 35
    "San Juan"_L1,         // 36
    "Santiago"_L1,         // 37
    "Santo Domingo"_L1,    // 38
    "St. John's"_L1,       // 39
    "Brasilia"_L1,         // 3a
    "Buenos Aires"_L1,     // 3b
    "Cayenne"_L1,          // 3c
    "Montevideo"_L1,       // 3d
    "Nuuk"_L1,             // 3e
    "Paramaribo"_L1,       // 3f
    "Recife"_L1,           // 40
    "Rio de Janeiro"_L1,   // 41
    "Sao Paulo"_L1,        // 42
    "Grytviken"_L1,        // 43
    "Ponta Delgada"_L1,    // 44
    "Cork"_L1,             // 45
    "Accra"_L1,            // 46
    "Bamako"_L1,           // 47
    "Cardiff"_L1,          // 48
    "Conakry"_L1,          // 49
    "Dakar"_L1,            // 4a
    "Dublin"_L1,           // 4b
    "Edinburgh"_L1,        // 4c
    "Freetown"_L1,         // 4d
    "Lisbon"_L1,           // 4e
    "London"_L1,           // 4f
    "Monrovia"_L1,         // 50
    "Nouakchott"_L1,       // 51
    "Ouagadougou"_L1,      // 52
    "Reykjavik"_L1,        // 53
    "Algiers"_L1,          // 54
    "Amsterdam"_L1,        // 55
    "Bangui"_L1,           // 56
    "Belgrade"_L1,         // 57
    "Berlin"_L1,           // 58
    "Brussels"_L1,         // 59
    "Budapest"_L1,         // 5a
    "Copenhagen"_L1,       // 5b
    "Douala"_L1,           // 5c
    "Geneva"_L1,           // 5d
    "Kinshasa"_L1,         // 5e
    "Lagos"_L1,            // 5f
    "Ljubljana"_L1,        // 60
    "Luanda"_L1,           // 61
    "Madrid"_L1,           // 62
    "Munich"_L1,           // 63
    "N'Djamena"_L1,        // 64
    "Oslo"_L1,             // 65
    "Paris"_L1,            // 66
    "Prague"_L1,           // 67
    "Rabat"_L1,            // 68
    "Rome"_L1,             // 69
    "Stockholm"_L1,        // 6a
    "Tripoli"_L1,          // 6b
    "Tunis"_L1,            // 6c
    "Vienna"_L1,           // 6d
    "Warsaw"_L1,           // 6e
    "Zagreb"_L1,           // 6f
    "Zurich"_L1,           // 70
    "Amman"_L1,            // 71
    "Ankara"_L1,           // 72
    "Beirut"_L1,           // 73
    "Bucharest"_L1,        // 74
    "Cairo"_L1,            // 75
    "Cape Town"_L1,        // 76
    "Harare"_L1,           // 77
    "Helsinki"_L1,         // 78
    "Istanbul"_L1,         // 79
    "Jerusalem"_L1,        // 7a
    "Khartoum"_L1,         // 7b
    "Kyiv"_L1,             // 7c
    "Lusaka"_L1,           // 7d
    "Maputo"_L1,           // 7e
    "Sofia"_L1,            // 7f
    "Addis Ababa"_L1,      // 80
    "Antananarivo"_L1,     // 81
    "Asmara"_L1,           // 82
    "Baghdad"_L1,          // 83
    "Damascus"_L1,         // 84
    "Dar es Salaam"_L1,    // 85
    "Djibouti"_L1,         // 86
    "Doha"_L1,             // 87
    "Kampala"_L1,          // 88
    "Manama"_L1,           // 89
    "Mecca"_L1,            // 8a
    "Mogadishu"_L1,        // 8b
    "Moscow"_L1,           // 8c
    "Nairobi"_L1,          // 8d
    "Riyadh"_L1,           // 8e
    "Sana'a"_L1,           // 8f
    "Saint Petersburg"_L1, // 90
    "Volgograd"_L1,        // 91
    "Abu Dhabi"_L1,        // 92
    "Muscat"_L1,           // 93
    "Port Louis"_L1,       // 94
    "Victoria"_L1,         // 95
    "Islamabad"_L1,        // 96
    "Male"_L1,             // 97
    "Tashkent"_L1,         // 98
    "Yekaterinburg"_L1,    // 99
    "Omsk"_L1,             // 9a
    "Dhaka"_L1,            // 9b
    "Novosibirsk"_L1,      // 9c
    "Beijing"_L1,          // 9d
    "Canton"_L1,           // 9e
    "Hong Kong"_L1,        // 9f
    "Kuala Lumpur"_L1,     // a0
    "Manila"_L1,           // a1
    "Perth"_L1,            // a2
    "Shanghai"_L1,         // a3
    "Singapore"_L1,        // a4
    "Taipei"_L1,           // a5
    "Tianjin"_L1,          // a6
    "Ulaanbaatar"_L1,      // a7
    "Darwin"_L1,           // a8
    "Adelaide"_L1,         // a9
    "Brisbane"_L1,         // aa
    "Canberra"_L1,         // ab
    "Guam"_L1,             // ac
    "Hobart"_L1,           // ad
    "Melbourne"_L1,        // ae
    "Sydney"_L1,           // af
    "Vladivostok"_L1,      // b0
    "Magadan"_L1,          // b1
    "Noumea"_L1,           // b2
    "Anadyr"_L1,           // b3
    "Wellington"_L1,       // b4
    "Adak"_L1,             // b5
    "Pago Pago"_L1,        // b6
    "Tehran"_L1,           // b7
    "Kabul"_L1,            // b8
    "Chennai (Madras)"_L1, // b9
    "Colombo"_L1,          // ba
    "Kolkata"_L1,          // bb
    "Mumbai (Bombay)"_L1,  // bc
    "New Delhi"_L1,        // bd
    "Kathmandu"_L1,        // be
    "Osaka"_L1,            // bf
    "Pyongyang"_L1,        // c0
    "Seoul"_L1,            // c1
    "Tokyo"_L1,            // c2
    "Yakutsk"_L1,          // c3
    "Athens"_L1,           // c4
    "Rangoon"_L1,          // c5
    "Ho Chi Minh City"_L1, // c6
    "Des Moines"_L1,       // c7
    "Bangkok"_L1,          // c8
    "Hanoi"_L1,            // c9
    "Jakarta"_L1,          // ca
    "Krasnoyarsk"_L1,      // cb
    "Kuwait City"_L1,      // cc
    "Phnom Penh"_L1,       // cd
};

bool knownPreferencesSize(qint64 size) {
    return size == 2952 || size == 2956 || size == preferencesLimit;
}

QString preferenceCityName(quint16 id) {
    return id < std::size(preferenceCities) ? preferenceCities[id].toString() : QString{};
}

class PreferencesFd {
public:
    explicit PreferencesFd(int fd) : value(fd) {}
    ~PreferencesFd() {
        if (value >= 0)
            ::close(value);
    }
    PreferencesFd(const PreferencesFd &) = delete;
    PreferencesFd &operator=(const PreferencesFd &) = delete;
    const int value;
};
} // namespace

IpodPreferences parseIpodPreferences(QByteArrayView bytes) {
    if (!knownPreferencesSize(bytes.size()))
        return {};
    const auto city = qFromLittleEndian<quint16>(bytes.data() + 0xb70);
    return {preferenceCityName(city), bytes[0xaf8] == 0 ? u"English"_s : QString{}};
}

std::optional<IpodPreferences> readIpodPreferences(const QString &mountPoint) {
    if (!QDir::isAbsolutePath(mountPoint) || mountPoint.contains(u'\0'))
        return std::nullopt;
    const auto path = QFile::encodeName(QDir::cleanPath(mountPoint));
    const PreferencesFd mount(
        ::open(path.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    if (mount.value < 0)
        return std::nullopt;
    const PreferencesFd control(
        ::openat(mount.value, "iPod_Control", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    if (control.value < 0)
        return errno == ENOENT ? std::optional(IpodPreferences{}) : std::nullopt;
    const PreferencesFd device(
        ::openat(control.value, "Device", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    if (device.value < 0)
        return errno == ENOENT ? std::optional(IpodPreferences{}) : std::nullopt;
    const PreferencesFd preferences(
        ::openat(device.value, "Preferences", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    struct stat info{};
    if (preferences.value < 0)
        return errno == ENOENT ? std::optional(IpodPreferences{}) : std::nullopt;
    if (::fstat(preferences.value, &info) != 0 || !S_ISREG(info.st_mode))
        return std::nullopt;
    if (!knownPreferencesSize(info.st_size))
        return IpodPreferences{};
    QFile file;
    if (!file.open(preferences.value, QIODevice::ReadOnly | QIODevice::Unbuffered,
                   QFileDevice::DontCloseHandle))
        return std::nullopt;
    const auto input = readBounded(file, preferencesLimit);
    if (!input || input.bytes.size() != info.st_size)
        return std::nullopt;
    return parseIpodPreferences(input.bytes);
}

} // namespace iput::core
