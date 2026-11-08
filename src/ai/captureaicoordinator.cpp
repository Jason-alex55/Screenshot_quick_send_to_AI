// SPDX-License-Identifier: GPL-3.0-or-later

#include "captureaicoordinator.h"

#include <QDateTime>

CaptureAiCoordinator::CaptureAiCoordinator(QObject* parent)
  : QObject(parent)
{}

void CaptureAiCoordinator::setProvider(ProviderAdapter* provider)
{
    if (m_provider == provider) {
        return;
    }
    if (m_provider) {
        disconnect(m_provider, nullptr, this, nullptr);
    }
    m_provider = provider;
    if (m_provider) {
        connect(m_provider,
                &ProviderAdapter::event,
                this,
                &CaptureAiCoordinator::handleProviderEvent);
    }
}

void CaptureAiCoordinator::beginCapture()
{
    m_operationId = QUuid::createUuid();
    m_autoSubmitted = false;
    m_activeHandle = 0;
    m_requests.clear();
}

bool CaptureAiCoordinator::onSelectionCommitted(const QImage& image)
{
    if (m_autoSubmitted) {
        return false;
    }
    m_autoSubmitted = true;
    return submit(image, CaptureImageSource::RawSelection) != 0;
}

RequestHandle CaptureAiCoordinator::onManualSearch(const QImage& image)
{
    return submit(image, CaptureImageSource::EditedCanvas);
}

bool CaptureAiCoordinator::cancelActiveRequest()
{
    if (!m_provider || m_activeHandle == 0) {
        return false;
    }
    const RequestHandle handle = m_activeHandle;
    m_provider->cancel(handle);
    m_activeHandle = 0;
    return true;
}

bool CaptureAiCoordinator::hasActiveRequest() const
{
    return m_activeHandle != 0;
}

QUuid CaptureAiCoordinator::operationId() const
{
    return m_operationId;
}

QString CaptureAiCoordinator::defaultPrompt()
{
    return QStringLiteral(
      "请分析这张截图，提炼关键信息，并直接回答其中可能隐含的问题。");
}

RequestHandle CaptureAiCoordinator::submit(const QImage& image,
                                           CaptureImageSource source)
{
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        emit unavailable(QStringLiteral("Screenshot is empty; no AI request was sent."));
        return 0;
    }
    if (!m_provider) {
        emit unavailable(QStringLiteral("No AI provider is configured."));
        return 0;
    }
    if (m_operationId.isNull()) {
        beginCapture();
    }

    ChatRequest request;
    request.profileId = QStringLiteral("default");
    request.conversationId = m_operationId.toString(QUuid::WithoutBraces);
    request.prompt = defaultPrompt();
    request.image = image.copy();
    request.imageSource = source;
    request.operationId = m_operationId;

    const RequestHandle handle = m_provider->send(request);
    m_requests.insert(handle, request);
    m_activeHandle = handle;
    emit requestQueued(request);
    return handle;
}

void CaptureAiCoordinator::handleProviderEvent(RequestHandle handle,
                                                const ChatEvent& event)
{
    if (!m_requests.contains(handle)) {
        return;
    }
    emit providerEvent(event);
    if (event.type == ChatEventType::Completed ||
        event.type == ChatEventType::Cancelled ||
        event.type == ChatEventType::Failed) {
        if (m_activeHandle == handle) {
            m_activeHandle = 0;
        }
        m_requests.remove(handle);
    }
}
