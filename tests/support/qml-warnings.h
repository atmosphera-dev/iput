// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringList>
#include <QtLogging>

namespace iput::test {

class QmlWarnings final {
public:
    enum class Output { Test, Stderr };
    explicit QmlWarnings(Output output);
    ~QmlWarnings();
    Q_DISABLE_COPY_MOVE(QmlWarnings)

    // Replay on the test thread through QtTest's handler, not ours.
    void report();
    static constexpr auto prefix = "iPut test: QML warning: ";

private:
    static void handle(QtMsgType type, const QMessageLogContext &context, const QString &text);

    Output m_output;
    QStringList m_messages;
};

} // namespace iput::test
