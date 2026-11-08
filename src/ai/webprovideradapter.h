// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "ai/provideradapter.h"

#include <QString>

// Web mode provider adapter. Unlike the API adapter, the web page renders its
// own replies, so this adapter does not emit streaming Delta events. It tracks
// the provider URL and readiness and, in a best-effort (Beta) fashion, tries
// to attach the screenshot to the page's input area via JavaScript.
class WebProviderAdapter final : public ProviderAdapter
{
    Q_OBJECT

public:
    explicit WebProviderAdapter(const QString& url,
                                const QString& userDataFolder,
                                QObject* parent = nullptr);

    RequestHandle send(const ChatRequest& request) override;
    void cancel(RequestHandle handle) override;

    QString url() const;
    QString userDataFolder() const;

private:
    QString m_url;
    QString m_userDataFolder;
    RequestHandle m_nextHandle = 1;
};
