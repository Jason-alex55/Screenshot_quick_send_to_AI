// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ai/provideradapter.h"

#include <QHash>
#include <QObject>

class CaptureAiCoordinator : public QObject
{
    Q_OBJECT

public:
    explicit CaptureAiCoordinator(QObject* parent = nullptr);

    void setProvider(ProviderAdapter* provider);
    void beginCapture();
    bool onSelectionCommitted(const QImage& image);
    RequestHandle onManualSearch(const QImage& image);
    bool cancelActiveRequest();

    bool hasActiveRequest() const;
    QUuid operationId() const;

    static QString defaultPrompt();

signals:
    void requestQueued(const ChatRequest& request);
    void providerEvent(const ChatEvent& event);
    void unavailable(const QString& reason);

private slots:
    void handleProviderEvent(RequestHandle handle, const ChatEvent& event);

private:
    RequestHandle submit(const QImage& image, CaptureImageSource source);

    ProviderAdapter* m_provider = nullptr;
    QUuid m_operationId;
    bool m_autoSubmitted = false;
    RequestHandle m_activeHandle = 0;
    QHash<RequestHandle, ChatRequest> m_requests;
};
