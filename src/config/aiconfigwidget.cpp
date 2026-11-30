// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "aiconfigwidget.h"

#include "core/flameshot.h"
#include "utils/confighandler.h"

#include <QCheckBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace {
const char* const kDeepSeekId = "deepseek";
const char* const kDoubaoId = "doubao";
} // namespace

AiConfigWidget::AiConfigWidget(QWidget* parent)
  : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    auto* intro = new QLabel(
      tr("<b>AI service</b> — every screenshot is sent to the service selected "
         "below. AIShot uses the official web pages, so you sign in once and "
         "the session is reused for the following captures."),
      this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* group = new QGroupBox(tr("Default service"), this);
    auto* groupLayout = new QVBoxLayout(group);

    m_deepSeekRadio = new QRadioButton(tr("DeepSeek"), group);
    m_doubaoRadio = new QRadioButton(tr("Doubao (豆包)"), group);
    groupLayout->addWidget(m_deepSeekRadio);
    groupLayout->addWidget(m_doubaoRadio);

    auto* buttonRow = new QHBoxLayout();
    m_signInButton = new QPushButton(group);
    buttonRow->addWidget(m_signInButton);
    buttonRow->addStretch(1);
    groupLayout->addLayout(buttonRow);

    m_statusLabel = new QLabel(group);
    m_statusLabel->setWordWrap(true);
    groupLayout->addWidget(m_statusLabel);

    layout->addWidget(group);

    // Sending behaviour. Off = the historical flow: the screenshot is attached
    // and stays in the composer until the user presses the page's Send button.
    auto* sendGroup = new QGroupBox(tr("Sending"), this);
    auto* sendLayout = new QVBoxLayout(sendGroup);
    m_autoSendCheck =
      new QCheckBox(tr("Send the screenshot automatically"), sendGroup);
    sendLayout->addWidget(m_autoSendCheck);
    m_autoSendHint = new QLabel(sendGroup);
    m_autoSendHint->setWordWrap(true);
    sendLayout->addWidget(m_autoSendHint);
    layout->addWidget(sendGroup);

    auto* guideButton = new QPushButton(tr("Run the getting-started guide"), this);
    layout->addWidget(guideButton);
    layout->addStretch(1);

    connect(m_deepSeekRadio, &QRadioButton::toggled, this, [this](bool checked) {
        if (checked) {
            applyProviderChoice();
        }
    });
    connect(m_doubaoRadio, &QRadioButton::toggled, this, [this](bool checked) {
        if (checked) {
            applyProviderChoice();
        }
    });
    connect(m_signInButton, &QPushButton::clicked, this, [this]() {
        Flameshot::instance()->useWebProvider(selectedProviderId());
    });
    connect(guideButton, &QPushButton::clicked, this, []() {
        Flameshot::instance()->showWelcomeWizard();
    });
    connect(m_autoSendCheck, &QCheckBox::toggled, this, [this](bool checked) {
        ConfigHandler().setAutoSendAiScreenshot(checked);
        updateComponents();
    });

    updateComponents();
}

QString AiConfigWidget::selectedProviderId() const
{
    return m_doubaoRadio->isChecked() ? QString::fromLatin1(kDoubaoId)
                                      : QString::fromLatin1(kDeepSeekId);
}

void AiConfigWidget::updateComponents()
{
    const bool doubao = ConfigHandler().defaultAiProvider() ==
                        QString::fromLatin1(kDoubaoId);
    // Blocking the signals keeps the radio buttons' initial state from writing
    // the configuration back on every refresh.
    const QSignalBlocker blockDeepSeek(m_deepSeekRadio);
    const QSignalBlocker blockDoubao(m_doubaoRadio);
    m_doubaoRadio->setChecked(doubao);
    m_deepSeekRadio->setChecked(!doubao);

    const QString name = doubao ? tr("Doubao (豆包)") : QStringLiteral("DeepSeek");
    m_signInButton->setText(tr("Open %1 and sign in").arg(name));
    m_statusLabel->setText(
      tr("Screenshots currently go to %1. Open the page once to sign in; "
         "later captures reuse the same session.")
        .arg(name));

    const bool autoSend = ConfigHandler().autoSendAiScreenshot();
    const QSignalBlocker blockAutoSend(m_autoSendCheck);
    m_autoSendCheck->setChecked(autoSend);
    m_autoSendHint->setText(
      autoSend
        ? tr("The screenshot is attached and sent straight away, exactly like "
             "pressing the page's Send button yourself.")
        : tr("The screenshot is only attached to the chat box. You press Send "
             "in the page after adding a question."));
}

void AiConfigWidget::applyProviderChoice()
{
    const QString providerId = selectedProviderId();
    ConfigHandler().setDefaultAiProvider(providerId);
    const QString name = providerId == QString::fromLatin1(kDoubaoId)
                           ? tr("Doubao (豆包)")
                           : QStringLiteral("DeepSeek");
    m_signInButton->setText(tr("Open %1 and sign in").arg(name));
    m_statusLabel->setText(
      tr("Screenshots currently go to %1. Open the page once to sign in; "
         "later captures reuse the same session.")
        .arg(name));
}
