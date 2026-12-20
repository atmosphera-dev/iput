// SPDX-License-Identifier: GPL-3.0-or-later
#include "qml-warnings.h"

#include <QMutex>
#include <QRegularExpression>
#include <cstdio>
#include <utility>

using namespace Qt::StringLiterals;

namespace iput::test {
namespace {
QMutex mutex;
QmlWarnings *active = nullptr;
QtMessageHandler previous = nullptr;

bool inCategory(QByteArrayView category, QByteArrayView name) {
    return category == name || (category.startsWith(name) && category[name.size()] == '.');
}

bool isQmlWarning(QtMsgType type, const QMessageLogContext &context, const QString &text) {
    if (type != QtWarningMsg && type != QtCriticalMsg)
        return false;
    const QByteArrayView category(context.category);
    // qmlWarning() can use the default category, including for compiled resources.
    static const QRegularExpression location(
        uR"((?:file:/+|qrc:/+|:/)[^\r\n]*\.qml:\d+(?::\d+)?:)"_s);
    return inCategory(category, "qml") || inCategory(category, "qt.qml") ||
           inCategory(category, "qt.quick") || location.match(text).hasMatch();
}

void printStderr(const QString &text) {
    std::fprintf(stderr, "%s\n", qPrintable(text));
}
} // namespace

QmlWarnings::QmlWarnings(Output output) : m_output(output) {
    const QMutexLocker lock(&mutex);
    Q_ASSERT(!active);
    previous = qInstallMessageHandler(handle);
    active = this;
}

QmlWarnings::~QmlWarnings() {
    const QMutexLocker lock(&mutex);
    qInstallMessageHandler(previous);
    active = nullptr;
}

void QmlWarnings::handle(QtMsgType type, const QMessageLogContext &context, const QString &text) {
    QtMessageHandler forward;
    {
        const QMutexLocker lock(&mutex);
        if (active && isQmlWarning(type, context, text)) {
            auto message = QLatin1StringView(prefix) + text;
            if (active->m_output == Output::Stderr)
                printStderr(message);
            else
                active->m_messages.append(std::move(message));
            return;
        }
        forward = previous;
    }
    if (forward)
        forward(type, context, text);
    else
        printStderr(qFormatLogMessage(type, context, text));
}

void QmlWarnings::report() {
    QStringList messages;
    QtMessageHandler forward;
    {
        const QMutexLocker lock(&mutex);
        messages.swap(m_messages);
        forward = previous;
    }
    for (const auto &message : messages)
        forward(QtWarningMsg, QMessageLogContext(), message);
}

} // namespace iput::test
