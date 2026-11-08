// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "webprovideradapter.h"

WebProviderAdapter::WebProviderAdapter(const QString& url,
                                       const QString& userDataFolder,
                                       QObject* parent)
  : ProviderAdapter(parent)
  , m_url(url)
  , m_userDataFolder(userDataFolder)
{}

RequestHandle WebProviderAdapter::send(const ChatRequest& request)
{
    Q_UNUSED(request)
    const RequestHandle handle = m_nextHandle++;
    // Web mode: the page renders its own reply. We only signal that the
    // request was accepted so the coordinator can advance its state.
    emit event(handle, { ChatEventType::Started, {}, {} });
    emit event(handle, { ChatEventType::Completed, {}, {} });
    return handle;
}

void WebProviderAdapter::cancel(RequestHandle handle)
{
    Q_UNUSED(handle)
}

QString WebProviderAdapter::url() const
{
    return m_url;
}

QString WebProviderAdapter::userDataFolder() const
{
    return m_userDataFolder;
}
