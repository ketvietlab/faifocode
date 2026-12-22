#pragma once

#include "agent/AgentSessionManager.h"

#include "MachineImageStage.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QJsonArray>
#include <QPointer>
#include <QVariantList>
#include <QVariantMap>

namespace faifocode {

// A message to a remote host whose images are on their way to its staging store. It keeps what
// the composer held at Send, so what was read then is what goes, whatever is edited meanwhile.
struct AgentSessionManager::ImageSend final {
    bool steering{false};
    QString prompt;
    // Steering only: what the transcript shows for a wrapped prompt.
    QString displayText;
    QVariantMap options;
    QVariantList attachments;
    // Steering only: the turn it was written for, which may end while the images are sent.
    QString turnId;
    QString provider;
    QString model;
    QString effort;
    QString permission;
    QPointer<remote::MachineImageStage> stage;
    // Set once every image arrived: how long the message may still wait for the machine to say
    // what its provider takes, or for the conversation's history.
    QDeadlineTimer waitUntil{QDeadlineTimer::Forever};
    // Pairs the submitted message with its journal echo.
    QString clientMessageId;
    // Every image arrived and the message itself is with the daemon; it can no longer be stopped.
    bool submitting{false};
    // turn/start is with the daemon and unanswered, so a lost connection says nothing about it.
    bool unconfirmed{false};
    struct Progress final {
        qint64 sent{0};
        qint64 total{0};
    };
    // By the composer's path, from the moment the images were read.
    QHash<QString, Progress> images;
    int shownPercent{-1};

    [[nodiscard]] QJsonArray attachmentIds() const {
        return stage ? QJsonArray::fromStringList(stage->attachmentIds()) : QJsonArray{};
    }
};

// Whether a composer attachment ({path, image}) is an image rather than a text file.
[[nodiscard]] bool isImageAttachment(const QVariantMap& attachment);

} // namespace faifocode
