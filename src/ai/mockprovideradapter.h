// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ai/provideradapter.h"

#include <QList>
#include <QSet>

class MockProviderAdapter final : public ProviderAdapter
{
    Q_OBJECT

public:
    explicit MockProviderAdapter(QObject* parent = nullptr);

    RequestHandle send(const ChatRequest& request) override;
    void cancel(RequestHandle handle) override;

    const QList<ChatRequest>& requests() const;
    bool wasCancelled(RequestHandle handle) const;
    void setCompleteImmediately(bool complete);

private:
    RequestHandle m_nextHandle = 1;
    QList<ChatRequest> m_requests;
    QSet<RequestHandle> m_cancelled;
    bool m_completeImmediately = true;
};
