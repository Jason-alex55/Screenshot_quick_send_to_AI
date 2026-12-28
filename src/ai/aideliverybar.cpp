// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors


#include "aideliverybar.h"
#include "ai/ailogging.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QVariantAnimation>
#include <QToolButton>

AiDeliveryBar::AiDeliveryBar(QWidget* parent)
  : QFrame(parent)
{
    setObjectName("aiDelivery");
    hide();
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(13, 4, 6, 4);
    row->setSpacing(6);
    m_status = new QLabel(this);
    m_status->setObjectName("aiDeliveryStatus");
    m_status->setWordWrap(true);
    row->addWidget(m_status, 1);
    auto button = [this, row](const QString& name, const QString& text) {
        auto* control = new QToolButton(this);
        control->setObjectName(name);
        control->setAutoRaise(true);
        control->setText(text);
        row->addWidget(control);
        return control;
    };
    m_retry = button("aiRetry", tr("Retry"));
    m_copy = button("aiCopyQuestion", tr("Copy question"));
    m_close = button("aiDismissStatus", QStringLiteral("×"));
    m_close->setToolTip(tr("Dismiss"));
    m_close->setAccessibleName(m_close->toolTip());
    connect(m_close, &QToolButton::clicked, this, &QWidget::hide);
    connect(m_copy, &QToolButton::clicked, this, [this] {
        QGuiApplication::clipboard()->setText(m_question.prompt);
        m_copy->setText(tr("Copied"));
    });
    connect(m_retry, &QToolButton::clicked, this, [this] {
        if (m_step == Step::ImageFailed) {
            emit retryImage();
        } else if (m_step == Step::PromptFailed) {
            writePrompt();
        }
    });
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &AiDeliveryBar::onTimeout);
}

void AiDeliveryBar::setHeadless(bool headless)
{
    m_headless = headless;
    if (m_headless) {
        hide();
    }
}

void AiDeliveryBar::attachmentFinished(const QString& result)
{
    if (m_step != Step::Adding) {
        return;
    }
    const auto doc = QJsonDocument::fromJson(result.toUtf8());
    if (!doc.isObject() || doc.object().contains("error")) {
        AiLog::failure(AiLog::Failure::Attachment);
        showStep(Step::ImageFailed, tr("Could not add image. Check your login and retry."));
    } else if (m_question.prompt.isEmpty()) {
        readyToSubmit();
    } else {
        showStep(Step::BeforePrompt, tr("Image added. Inserting question…"), 250);
    }
}

void AiDeliveryBar::promptFinished(bool ok)
{
    if (m_step == Step::Writing) {
        if (ok) {
            readyToSubmit();
        } else {
            promptFailed();
        }
    }
}

void AiDeliveryBar::loadFailed()
{
    if (m_step == Step::Loading) {
        AiLog::failure(AiLog::Failure::Navigation);
        showStep(Step::ImageFailed, tr("Page unavailable. Refresh the page, then retry."));
    }
}

void AiDeliveryBar::pageChanging()
{
    // Never carry a delayed write or click across a full page navigation.
    if (m_step == Step::BeforePrompt || m_step == Step::Writing ||
        m_step == Step::BeforeSubmit || m_step == Step::Submitting) {
        emit cancelRequested();
        showStep(Step::Finished, tr("Page changed. Check the image and question before sending."));
    }
}

void AiDeliveryBar::pageDestroyed()
{
    // An explicit refresh replaces the host. Keep the retry action when
    // no file has been attached yet, but never re-add a confirmed one.
    if (m_step != Step::Idle && m_step != Step::Loading &&
        m_step != Step::ImageFailed) {
        showStep(Step::Finished, tr("Page changed. Check the image and question before sending."));
    }
}

void AiDeliveryBar::reset()
{
    m_timer.stop();
    if (m_host && m_step != Step::Idle) {
        emit cancelRequested();
    }
    m_step = Step::Idle;
    m_question = {};
    hide();
}

void AiDeliveryBar::prepare(const ai::Question& question, bool fileReady)
{
    reset();
    m_question = question;
    if (fileReady) {
        showStep(Step::Loading, tr("Waiting for the AI page…"), 20000);
    } else {
        showStep(Step::ImageFailed, tr("Could not save screenshot. Check disk space and permissions."));
    }
}

bool AiDeliveryBar::beginAttachment()
{
    if (m_step != Step::Loading || !m_host) {
        return false;
    }
    showStep(Step::Adding, tr("Adding screenshot…"));
    return true;
}

void AiDeliveryBar::showStep(Step step, const QString& message, int timeout)
{
    m_timer.stop();
    m_step = step;
    m_status->setText(message);
    emit statusChanged();
    const bool failed = step == Step::ImageFailed || step == Step::PromptFailed;
    m_retry->setVisible(failed);
    m_retry->setText(step == Step::PromptFailed ? tr("Retry question") : tr("Retry"));
    m_copy->setText(tr("Copy question"));
    m_copy->setVisible((failed || step == Step::Finished) && !m_question.prompt.isEmpty());
    m_close->setVisible(failed || step == Step::Finished);
    if (!m_headless) {
        show();
    }
    if (timeout > 0) {
        m_timer.start(timeout);
    }
}

void AiDeliveryBar::onTimeout()
{
    switch (m_step) {
        case Step::Loading:
            AiLog::failure(AiLog::Failure::LoadTimeout);
            showStep(Step::ImageFailed, tr("Page not ready. Sign in or refresh, then retry."));
            break;
        case Step::BeforePrompt:
            writePrompt();
            break;
        case Step::Writing:
            promptFailed();
            break;
        case Step::BeforeSubmit:
            showStep(Step::Submitting, tr("Waiting for the send button…"), 14000);
            if (m_host) {
                emit submitRequested();
            } else {
                submissionFinished(false);
            }
            break;
        case Step::Submitting:
            if (m_host) {
                emit cancelRequested();
            }
            submissionFinished(false);
            break;
        default:
            break;
    }
}

void AiDeliveryBar::writePrompt()
{
    // Preserve the original 3 s budget, including the 250 ms settling time.
    showStep(Step::Writing, tr("Image added. Inserting question…"), 2750);
    if (m_host) {
        emit promptRequested(m_question.prompt);
    } else {
        promptFailed();
    }
}

void AiDeliveryBar::promptFailed()
{
    AiLog::failure(AiLog::Failure::Prompt);
    if (m_host) {
        emit cancelRequested();
    }
    showStep(Step::PromptFailed, m_question.mode == ai::SendMode::Automatic
        ? tr("Question not verified. Auto-send paused.")
        : tr("Question not verified. Retry or paste it manually."));
}

void AiDeliveryBar::readyToSubmit()
{
    if (m_question.mode == ai::SendMode::Automatic) {
        showStep(Step::BeforeSubmit, tr("Preparing to submit…"),
                 m_question.prompt.isEmpty() ? 700 : 350);
    } else {
        showStep(Step::Finished, tr("Ready. Send from the web page."));
    }
}

void AiDeliveryBar::submissionFinished(bool triggered)
{
    if (m_step == Step::Submitting) {
        if (!triggered) {
            AiLog::failure(AiLog::Failure::Submission);
        }
        showStep(Step::Finished, triggered
          ? tr("Submission triggered. Check the web page for confirmation.")
          : tr("Submission uncertain. Check the web page before sending manually."));
    }
}
