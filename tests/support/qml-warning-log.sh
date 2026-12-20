# SPDX-License-Identifier: GPL-3.0-or-later

test_qml_warning_log() {
    cat "$1" >&2 || return
    local status=0
    grep -Fq 'iPut test: QML warning: ' "$1" || status=$?
    [[ $status == 1 ]]
}
