// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "quickcommands.h"
#include <QImage>
#include <QObject>
#include <QRect>
#include <QSet>
#include <QString>

#include <memory>

class AiConversationWindow;

// The "one screenshot -> the AI page" pipeline, split out of Flameshot.
//
// Owns the conversation window plus everything that moves a captured image
// into a provider page:
//   - the temp JPEG that CDP needs on disk (screenshots are sensitive, so it
//     is dropped shortly after injection and force-removed on shutdown),
//   - per-shot send de-duplication (each provider receives a shot once),
//   - the choice "reuse the loaded page" vs "navigate on first use".
//
// What stays in Flameshot: presenting the window (park / restore / dismiss),
// the tray menu, and the capture lifecycle. Those drive the window directly
// and are not part of this pipeline.
//
// READ FIRST: src/ai/docs/INVARIANTS.md - the window must never be hidden and
// an already-loaded page must never be re-navigated. Both rules are enforced
// here; do not add a navigation to the reuse path.
class AiSession : public QObject
{
    Q_OBJECT

public:
    explicit AiSession(QObject* parent = nullptr);
    ~AiSession() override;

    // Creates the window, registers the web providers and warms the default
    // page while it sits offscreen. Idempotent.
    void init();

    // Re-applies General/defaultAiProvider + General/customAiProviders to the
    // live window: newly added sites appear as tabs, removed ones are dropped,
    // and the default send target is kept valid. Called after Settings edits.
    void reloadProviders();

    // Destroys the window while QApplication is still alive, so WebView2 can
    // close its controller and release the per-provider user data folder.
    // Idempotent.
    void release();

    // A capture was accepted: store the image, place the window next to
    // `besideAnchor` and send the shot to the current default target.
    void submitScreenshot(const QImage& image, const QRect& besideAnchor,
                          const ai::Question& question = {});

    // The window was opened from the tray or the hotkey: no new screenshot.
    void presentDefaultProvider();

    // The application is quitting: allow the window to really close.
    void prepareForQuit();

    AiConversationWindow* window() const { return m_window.get(); }

private slots:
    // A provider page finished navigating for the first time: inject into it.
    void onProviderLoaded(const QString& providerId, const QString& url);
    // The user clicked another provider tab while a shot is pending.
    void onProviderSwitched(const QString& providerId);
    // CDP finished attaching the file: schedule the temp file's removal.
    void onFileInjected(const QString& providerId, const QString& resultJson);

private:
    // Writes the pending screenshot to a fresh temp JPEG. False on failure.
    bool savePendingImage();
    void sendToTarget(const QString& targetId);
    void sendImageToProvider(const QString& providerId);
    // Deletes temp screenshots left behind by a previous run.
    void cleanupStaleTempFiles();
    static QString tempFilePath();

    std::unique_ptr<AiConversationWindow> m_window;
    QString m_pendingFilePath;
    QImage m_pendingImage;
    ai::Question m_question;
    // Providers that already received the pending shot.
    QSet<QString> m_sentProviders;
    // Every temp screenshot created in this run, so none survives the process.
    QSet<QString> m_tempFiles;
};
