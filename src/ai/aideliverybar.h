// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors


#pragma once

#include "ai/quickcommands.h"
#include <QFrame>
#include <QPointer>
#include <QTimer>
#include <QVariantAnimation>

class QLabel;
class QToolButton;

// One bar per AI tab. Only an explicit request can arm an attachment.
// A navigation, preload or retry of the text alone must not re-add it.
class AiDeliveryBar final : public QFrame
{
    Q_OBJECT
public:
    explicit AiDeliveryBar(QWidget* parent);
    void applyTheme();
    // Keep the delivery state machine running without ever showing the bar.
    // The AI window uses this: it shows no delivery hints to the user.
    void setHeadless(bool headless);

    // Only the five page notifications and three commands below are needed.
    // The offline fixture supplies this same interface without a browser.
    template<typename Page>
    void bind(Page* host)
    {
        if (m_host) {
            disconnect(m_host.data(), nullptr, this, nullptr);
            disconnect(this, nullptr, m_host.data(), nullptr);
        }
        m_host = host;
        connect(host, &Page::fileInjected, this, &AiDeliveryBar::attachmentFinished);
        connect(host, &Page::promptInserted, this, &AiDeliveryBar::promptFinished);
        connect(host, &Page::autoSendFinished, this, &AiDeliveryBar::submissionFinished);
        connect(host, &Page::navigationFailed, this, &AiDeliveryBar::loadFailed);
        connect(host, &Page::navigationStarted, this, &AiDeliveryBar::pageChanging);
        connect(host, &QObject::destroyed, this, &AiDeliveryBar::pageDestroyed);
        connect(this, &AiDeliveryBar::cancelRequested, host, &Page::cancelComposition);
        connect(this, &AiDeliveryBar::promptRequested, host, &Page::insertPrompt);
        connect(this, &AiDeliveryBar::submitRequested, host, &Page::autoSend);
    }
    void reset();
    void prepare(const ai::Question& question, bool fileReady = true);
    bool beginAttachment();

signals:
    void retryImage();
    void statusChanged();
    void cancelRequested();
    void promptRequested(const QString& prompt);
    void submitRequested();

private:
    enum class Step {
        Idle, Loading, Adding, BeforePrompt, Writing, BeforeSubmit, Submitting,
        ImageFailed, PromptFailed, Finished
    };
    void showStep(Step step, const QString& message, int timeout = 0);
    void onTimeout();
    void writePrompt();
    void promptFailed();
    void readyToSubmit();
    void attachmentFinished(const QString& result);
    void promptFinished(bool ok);
    void loadFailed();
    void pageChanging();
    void pageDestroyed();
    void submissionFinished(bool triggered);

    Step m_step = Step::Idle;
    QTimer m_timer;
    QVariantAnimation m_reveal;
    bool m_headless = false;
    ai::Question m_question;
    QPointer<QObject> m_host;
    QLabel* m_status;
    QToolButton* m_retry;
    QToolButton* m_copy;
    QToolButton* m_close;
};
