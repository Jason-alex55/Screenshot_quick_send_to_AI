// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "aiconfigwidget.h"

#include "core/flameshot.h"
#include "utils/confighandler.h"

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
