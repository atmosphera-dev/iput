// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview-player.h"

#include <QCoreApplication>

using iput::preview::PreviewSession;

PreviewPlayer::PreviewPlayer(QObject *parent) : QObject(parent) {
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, &m_session,
            &PreviewSession::stop);
    connect(&m_session, &PreviewSession::mediaChanged, this, &PreviewPlayer::mediaChanged);
    connect(&m_session, &PreviewSession::metaLineChanged, this, &PreviewPlayer::metaLineChanged);
    connect(&m_session, &PreviewSession::stateChanged, this, &PreviewPlayer::stateChanged);
    connect(&m_session, &PreviewSession::positionChanged, this, &PreviewPlayer::positionChanged);
    connect(&m_session, &PreviewSession::positionTextChanged, this,
            &PreviewPlayer::positionTextChanged);
    connect(&m_session, &PreviewSession::durationChanged, this, &PreviewPlayer::durationChanged);
    connect(&m_session, &PreviewSession::volumeChanged, this, &PreviewPlayer::volumeChanged);
    connect(&m_session, &PreviewSession::autoplayChanged, this, &PreviewPlayer::autoplayChanged);
    connect(&m_session, &PreviewSession::playbackEnded, this, &PreviewPlayer::playbackEnded);
}
