#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Shell adapter for the owner-verified daemon lifecycle in daemon_launch.py.

test_daemon_helper=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../vm" && pwd)/daemon_launch.py
test_daemon_pid=
test_daemon_owner=

test_daemon_stop() {
    local status=0
    if [[ -n $test_daemon_pid ]]; then
        if [[ -n ${IPUT_DAEMON[1]:-} ]]; then
            printf '\n' >&"${IPUT_DAEMON[1]}" || :
        fi
        wait "$test_daemon_pid" || status=$?
        test_daemon_pid=
        test_daemon_owner=
    fi
    return "$status"
}

test_daemon_start() {
    test_daemon_stop || return
    coproc IPUT_DAEMON { python3 "$test_daemon_helper" launch "$@"; }
    test_daemon_pid=${IPUT_DAEMON_PID:-}
    if [[ -z ${IPUT_DAEMON[0]:-} ]] ||
        ! IFS= read -r -t 50 test_daemon_owner <&"${IPUT_DAEMON[0]}"; then
        printf 'Test daemon did not become ready\n' >&2
        test_daemon_stop || :
        return 1
    fi
}

test_daemon_wait_property() {
    python3 "$test_daemon_helper" wait-property "$test_daemon_owner" "$@"
}
