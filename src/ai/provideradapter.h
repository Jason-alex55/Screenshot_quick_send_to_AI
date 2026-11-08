// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QImage>
#include <QObject>
#include <QString>
#include <QUuid>

enum class CaptureImageSource
{
    RawSelection,
    EditedCanvas,
};

struct ChatRequest
{
    QString profileId;
    QString conversationId;
    QString prompt;
    QImage image;
    CaptureImageSource imageSource = CaptureImageSource::RawSelection;
    QUuid operationId;
};

enum class ChatEventType
{
    Started,
    Delta,
    Completed,
    Cancelled,
    Failed,
};

struct ChatEvent
{
    ChatEventType type = ChatEventType::Started;
    QString text;
    QString error;
};

using RequestHandle = quint64;

Q_DECLARE_METATYPE(ChatRequest)
Q_DECLARE_METATYPE(ChatEvent)

class ProviderAdapter : public QObject
{
    Q_OBJECT

public:
    explicit ProviderAdapter(QObject* parent = nullptr)
      : QObject(parent)
    {}
    ~ProviderAdapter() override = default;

    virtual RequestHandle send(const ChatRequest& request) = 0;
    virtual void cancel(RequestHandle handle) = 0;

signals:
    void event(RequestHandle handle, const ChatEvent& event);
};
