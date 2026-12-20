// SPDX-License-Identifier: GPL-3.0-or-later
import QtQml

QtObject {
    id: root
    property Connections connections: Connections {
        target: root
        function onPlantedMissingSignal() {}
    }
}
