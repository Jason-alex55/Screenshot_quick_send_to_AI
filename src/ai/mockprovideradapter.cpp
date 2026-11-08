// SPDX-License-Identifier: GPL-3.0-or-later

#include "mockprovideradapter.h"

#include <QTimer>

MockProviderAdapter::MockProviderAdapter(QObject* parent)
  : ProviderAdapter(parent)
{}

RequestHandle MockProviderAdapter::send(const ChatRequest& request)
{
    const RequestHandle handle = m_nextHandle++;
    m_requests.append(request);
    emit event(handle, { ChatEventType::Started, {}, {} });

    QTimer::singleShot(0, this, [this, handle]() {
        if (m_cancelled.contains(handle)) {
            return;
        }
        if (m_completeImmediately) {
            emit event(handle,
                       { ChatEventType::Delta, QStringLiteral("mock"), {} });
        }
        emit event(handle, { ChatEventType::Completed, {}, {} });
    });
    return handle;
}

void MockProviderAdapter::cancel(RequestHandle handle)
{
    if (m_cancelled.contains(handle)) {
        return;
    }
    m_cancelled.insert(handle);
    emit event(handle, { ChatEventType::Cancelled, {}, {} });
}

const QList<ChatRequest>& MockProviderAdapter::requests() const
{
    return m_requests;
}

bool MockProviderAdapter::wasCancelled(RequestHandle handle) const
{
    return m_cancelled.contains(handle);
}

void MockProviderAdapter::setCompleteImmediately(bool complete)
{
    m_completeImmediately = complete;
}
