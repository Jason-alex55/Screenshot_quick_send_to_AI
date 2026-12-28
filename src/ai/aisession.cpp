// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "aisession.h"

#include "ai/aiproviders.h"
#include "ai/aiconversationwindow.h"
#include "ai/ailogging.h"
#include "utils/confighandler.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <QtGlobal>
#include <algorithm>

namespace {
// How long an injected screenshot stays on disk after CDP attached it. The
// page reads the file asynchronously while it uploads, so removing it right
// away can make the site report a corrupt image.
constexpr int kTempFileGraceMs = 30000;
// Anything older than this is residue from a run whose grace timer never
// fired (crash, kill, reboot).
constexpr int kStaleTempFileAgeSecs = 3600;
} // namespace

AiSession::AiSession(QObject* parent)
  : QObject(parent)
{}

AiSession::~AiSession()
{
    // Normally release() already ran from aboutToQuit. This is the safety net
    // for a window that never got that far.
    release();
}

void AiSession::init()
{
    if (m_window) {
        return;
    }

    m_window = std::make_unique<AiConversationWindow>();

    // Each provider has its own tab and an isolated WebView2 user data folder,
    // so login cookies are never shared between them. The provider picked in
    // the welcome wizard is registered first: it owns the leftmost tab, which
    // is the default send target. Tabs are never reordered at runtime because
    // that hides a WebView2 host and permanently kills its renderer.
    const QString base =
      QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    // User-opened browsing tabs get a throw-away profile each. None of them
    // survives a restart, so wipe the directory before any environment exists
    // (one environment per folder is a WebView2 rule).
    QDir(base + QStringLiteral("/webview/tabs")).removeRecursively();

    connect(m_window.get(),
            &AiConversationWindow::webNavigationCompleted,
            this,
            &AiSession::onProviderLoaded);
    connect(m_window.get(),
            &AiConversationWindow::webProviderSwitched,
            this,
            &AiSession::onProviderSwitched);
    connect(m_window.get(),
            &AiConversationWindow::webFileInjected,
            this,
            &AiSession::onFileInjected);
    connect(m_window.get(),
            &AiConversationWindow::retryImageRequested,
            this,
            &AiSession::sendImageToProvider);

    // Built-ins + custom sites from Settings; the resolved default is
    // registered first so it owns the leftmost tab. Tabs are never reordered
    // at runtime because that hides a WebView2 host.
    reloadProviders();

    // Warm the default provider while the process sits in the tray. Creating
    // the WebView2 environment and loading a chat page takes seconds, and the
    // first screenshot used to pay for all of it. Delayed so the tray icon,
    // the hotkey registration and the welcome wizard get the first slice of
    // the event loop; the window stays offscreen and taskbar-less meanwhile.
    QTimer::singleShot(
      900, m_window.get(), &AiConversationWindow::preloadWebProviders);

    cleanupStaleTempFiles();
}

void AiSession::reloadProviders()
{
    if (!m_window) {
        return;
    }
    const QString base =
      QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const QVector<AiProviderSpec> specs = ai::allProviders();

    QStringList desiredIds;
    for (const AiProviderSpec& spec : specs) {
        desiredIds.append(spec.id);
    }

    // A custom provider removed in Settings loses its tab and profile. A
    // removed provider must not keep receiving screenshots.
    const QStringList currentIds = m_window->webProviderIds();
    for (const QString& id : currentIds) {
        if (!desiredIds.contains(id)) {
            m_window->removeWebProvider(id);
            m_sentProviders.remove(id);
            AiLog::info(QStringLiteral("provider removed: %1").arg(id));
        }
    }

    QString defaultId = ConfigHandler().defaultAiProvider();
    if (!desiredIds.contains(defaultId)) {
        defaultId = desiredIds.contains(QStringLiteral("chatgpt"))
                      ? QStringLiteral("chatgpt")
                      : (desiredIds.isEmpty() ? QString() : desiredIds.constFirst());
        if (!defaultId.isEmpty()) {
            ConfigHandler().setDefaultAiProvider(defaultId);
        }
        AiLog::warn(QStringLiteral("default AI provider missing, fell back to %1")
                      .arg(defaultId));
    }

    // On startup the default provider is registered first: the leftmost tab
    // is the default send target. A site added at runtime that is the default
    // is inserted as the first tab (shifting indices only, existing pages are
    // untouched); the final setDefaultWebProvider() also moves the default tab
    // to the front when it already existed.
    QVector<AiProviderSpec> order = specs;
    if (m_window->webProviderIds().isEmpty()) {
        std::stable_sort(order.begin(),
                         order.end(),
                         [&defaultId](const AiProviderSpec& a,
                                      const AiProviderSpec& b) {
                             return a.id == defaultId && b.id != defaultId;
                         });
    }

    for (const AiProviderSpec& spec : order) {
        if (!m_window->hasWebProvider(spec.id)) {
            WebProvider provider;
            provider.id = spec.id;
            provider.name = spec.name;
            provider.url = spec.url;
            provider.userDataFolder =
              base + QStringLiteral("/webview/") + spec.id;
            provider.custom = !spec.builtIn;
            m_window->registerWebProvider(provider, spec.id == defaultId);
            AiLog::info(QStringLiteral("provider registered: %1 (%2)")
                          .arg(spec.id, AiLog::safeUrl(spec.url)));
        } else {
            m_window->updateWebProviderName(spec.id, spec.name);
        }
    }
    if (!defaultId.isEmpty()) {
        m_window->setDefaultWebProvider(defaultId);
    }
}


void AiSession::release()
{
    if (!m_window) {
        return;
    }
    // WebView2Host's destructor calls controller->Close(). Without an explicit
    // teardown the per-provider user data folder stays locked and the next
    // launch fails with "ENV CREATE FAILED".
    AiLog::info(QStringLiteral("release: closing the conversation window"));
    m_window.reset();

    // A screenshot queued for delayed deletion is still on disk when the
    // process exits inside the grace window. Screenshots are sensitive: never
    // let one survive the session.
    for (const QString& path : m_tempFiles) {
        QFile::remove(path);
    }
    m_tempFiles.clear();
    m_pendingFilePath.clear();
    m_pendingImage = QImage();
    AiLog::info(QStringLiteral("release: done"));
}

void AiSession::prepareForQuit()
{
    if (m_window) {
        m_window->setQuitRequested(true);
    }
}

void AiSession::submitScreenshot(const QImage& image, const QRect& besideAnchor,
                                 const ai::Question& question)
{
    AiLog::info(QStringLiteral("submitScreenshot: null=%1 anchor=(%2,%3 %4x%5)")
                  .arg(image.isNull())
                  .arg(besideAnchor.x())
                  .arg(besideAnchor.y())
                  .arg(besideAnchor.width())
                  .arg(besideAnchor.height()));
    if (image.isNull() || !m_window) {
        return;
    }
    // Keep the current shot even when the temporary directory is unavailable.
    // Retrying must never pick up the previous shot.
    m_pendingImage = image;
    m_pendingFilePath.clear();
    // A *new* shot is the only thing that may move the window: it opens next
    // to the selection being sent. Re-sending the same shot to another
    // provider (the user clicking a tab) must not move anything.
    m_window->setBesideAnchor(besideAnchor);
    m_sentProviders.clear();
    m_window->clearDeliveries();
    m_question = ai::resolveQuestion(question);
    const QString target = m_question.providerId.isEmpty()
                             ? m_window->defaultTargetId()
                             : m_question.providerId;
    AiLog::debug(QStringLiteral("submitScreenshot: target=%1")
                   .arg(target));
    sendToTarget(target);
}

void AiSession::presentDefaultProvider()
{
    if (!m_window) {
        return;
    }
    // Opened from the tray, not from a capture: no selection to sit beside, so
    // the window goes to its default spot instead of an old capture's corner.
    m_window->setBesideAnchor(QRect());
    const QString providerId = m_window->defaultWebProviderId();
    if (providerId.isEmpty()) {
        return;
    }
    // Reuse the existing page. Navigating again would wipe the conversation
    // history, which must survive across screenshots.
    m_window->openWebProvider(providerId);
}

bool AiSession::savePendingImage()
{
    // Web providers need a real file on disk for CDP DOM.setFileInputFiles.
    // The image also stays in memory so it can be re-sent when the user
    // switches tabs without re-capturing.
    m_pendingFilePath = tempFilePath();
    // The JPEG writer consumes standard RGB pixels directly. Keep the
    // conversion for premultiplied alpha and less common input layouts.
    const auto format = m_pendingImage.format();
    const QImage normalized =
      (format == QImage::Format_RGB32 || format == QImage::Format_ARGB32 ||
       format == QImage::Format_RGB888)
        ? m_pendingImage
        : m_pendingImage.convertToFormat(QImage::Format_RGB888);
    QSaveFile file(m_pendingFilePath);
    if (!file.open(QIODevice::WriteOnly) || !normalized.save(&file, "JPEG", 90) ||
        !file.commit()) {
        AiLog::failure(AiLog::Failure::Storage);
        m_pendingFilePath.clear();
        return false;
    }
    m_tempFiles.insert(m_pendingFilePath);
    AiLog::debug(QStringLiteral("temp screenshot saved: %1 bytes=%2")
                   .arg(QFileInfo(m_pendingFilePath).fileName())
                   .arg(QFileInfo(m_pendingFilePath).size()));
    return true;
}

QString AiSession::tempFilePath()
{
    const QString base =
      QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(base + QStringLiteral("/temp"));
    return base + QStringLiteral("/temp/") +
           QUuid::createUuid().toString(QUuid::WithoutBraces) +
           QStringLiteral(".jpg");
}

void AiSession::sendToTarget(const QString& targetId)
{
    if (targetId.isEmpty() || !m_window) {
        return;
    }
    // Each provider receives the current screenshot only once (DeepSeek
    // appends instead of replacing, so repeated sends pile up duplicates).
    if (m_sentProviders.contains(targetId)) {
        // Already got this shot: only bring its tab to the front. Re-navigating
        // would erase the conversation the user is having on that page.
        m_window->activateWebProvider(targetId);
        m_window->showForRequest();
        return;
    }
    m_sentProviders.insert(targetId);
    sendImageToProvider(targetId);
}

void AiSession::sendImageToProvider(const QString& providerId)
{
    if (!m_window) {
        return;
    }
    // NOTE: the "open beside the capture" anchor is set by submitScreenshot()
    // only. A re-send of the pending shot to another provider is a tab switch,
    // not a new capture, and must leave the window alone.
    if (m_pendingFilePath.isEmpty() || !QFile::exists(m_pendingFilePath)) {
        if (m_pendingImage.isNull()) {
            return;
        }
        if (!savePendingImage()) {
            m_window->activateWebProvider(providerId);
            m_window->prepareDelivery(providerId, m_question, false);
            m_window->showForRequest();
            return;
        }
    }
    // The window is parked offscreen while the user selects a region. It must
    // be shown again BEFORE any CDP work: injecting into a window that is
    // still outside the desktop silently hangs, which is exactly the "second
    // screenshot shows a blank page" symptom.
    m_window->showForRequest();

    m_window->prepareDelivery(providerId, m_question, true);
    // Keep the current page alive. The whole point of web-mode chat is that
    // the user can continue a conversation across screenshots, so an
    // already-loaded provider must NEVER be re-navigated or rebuilt. Only the
    // first open (or the user's explicit Refresh click) creates a new page.
    if (m_window->isProviderLoaded(providerId)) {
        AiLog::info(QStringLiteral("inject: reuse %1").arg(providerId));
        m_window->activateWebProvider(providerId);
        // Let the window move and the tab switch settle before issuing CDP
        // commands. A zero-delay hop is not enough: SetWindowPos on the
        // top-level window and the tab page's show/resize are still in flight,
        // and DOM commands sent into that window are dropped.
        const QString file = m_pendingFilePath;
        QTimer::singleShot(120, this, [this, providerId, file]() {
            if (m_window && m_pendingFilePath == file) {
                m_window->injectWebFileTo(providerId, file);
            }
        });
    } else {
        AiLog::info(QStringLiteral("inject: first load %1").arg(providerId));
        m_window->openWebProvider(providerId);
    }
}

void AiSession::onProviderLoaded(const QString& providerId, const QString& url)
{
    if (!m_sentProviders.contains(providerId)) {
        return;
    }
    AiLog::debug(QStringLiteral("navigation completed for target: %1 %2")
                  .arg(providerId, AiLog::safeUrl(url)));
    if (m_pendingFilePath.isEmpty() || !m_window) {
        return;
    }
    m_window->injectWebFileTo(providerId, m_pendingFilePath);
}

void AiSession::onProviderSwitched(const QString& providerId)
{
    if (!m_window) {
        return;
    }
    if (m_pendingImage.isNull()) {
        // No shot pending: just bring the tab to the front, keep its history.
        m_window->activateWebProvider(providerId);
        m_window->showForRequest();
        return;
    }
    // The user clicked a tab; re-send the pending screenshot to that target.
    sendToTarget(providerId);
}

void AiSession::onFileInjected(const QString& providerId,
                               const QString& resultJson)
{
    // Delay deletion: the page reads the injected file asynchronously during
    // the upload, so removing it immediately can cause a "corrupt file" error.
    const QString filePath = m_pendingFilePath;
    QTimer::singleShot(kTempFileGraceMs, this, [this, filePath]() {
        QFile::remove(filePath);
        m_tempFiles.remove(filePath);
    });
    Q_UNUSED(providerId)
    Q_UNUSED(resultJson)
    AiLog::debug(QStringLiteral("attachment callback received"));
}

void AiSession::cleanupStaleTempFiles()
{
    const QString base =
      QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const QDir dir(base + QStringLiteral("/temp"));
    if (!dir.exists()) {
        return;
    }
    const QDateTime cutoff =
      QDateTime::currentDateTime().addSecs(-kStaleTempFileAgeSecs);
    const QFileInfoList files =
      dir.entryInfoList(QStringList{ QStringLiteral("*.jpg") }, QDir::Files);
    int removed = 0;
    for (const QFileInfo& info : files) {
        if (info.lastModified() < cutoff &&
            QFile::remove(info.absoluteFilePath())) {
            ++removed;
        }
    }
    if (removed > 0) {
        AiLog::info(
          QStringLiteral("removed stale temp screenshots: %1").arg(removed));
    }
}
