// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "aiconfigwidget.h"

#include "ai/aisettings.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

AiConfigWidget::AiConfigWidget(QWidget* parent)
  : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);

    // --- API transport ("AI Chat" tab) ---
    auto* apiGroupTitle = new QLabel(
      tr("<b>AI Chat (API)</b> — send screenshots to any OpenAI-compatible "
         "service by API key. Enable it to add the \"AI Chat\" tab."),
      this);
    apiGroupTitle->setWordWrap(true);
    layout->addWidget(apiGroupTitle);

    m_chatEnabledCheck =
      new QCheckBox(tr("Enable AI Chat (API) transport"), this);
    layout->addWidget(m_chatEnabledCheck);

    auto* form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignRight);

    m_apiKeyEdit = new QLineEdit(this);
    m_apiKeyEdit->setEchoMode(QLineEdit::Password);
    m_apiKeyEdit->setPlaceholderText(tr("sk-..."));
    m_apiKeyEdit->setClearButtonEnabled(true);
    form->addRow(tr("API Key:"), m_apiKeyEdit);

    m_baseUrlEdit = new QLineEdit(this);
    m_baseUrlEdit->setPlaceholderText(
      tr("https://api.deepseek.com (no trailing /chat/completions)"));
    form->addRow(tr("Base URL:"), m_baseUrlEdit);

    m_modelEdit = new QLineEdit(this);
    m_modelEdit->setPlaceholderText(tr("deepseek-flash"));
    form->addRow(tr("Model:"), m_modelEdit);

    layout->addLayout(form);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    layout->addWidget(m_statusLabel);

    // --- Web providers sign-in ---
    auto* webGroupTitle = new QLabel(
      tr("<b>Web providers</b> — sign in to use the DeepSeek / Doubao web "
         "chat. These are used when their tab is the leftmost tab."),
      this);
    webGroupTitle->setWordWrap(true);
    layout->addWidget(webGroupTitle);

    auto* openDeepSeek = new QPushButton(tr("Sign in to DeepSeek"), this);
    auto* openDoubao = new QPushButton(tr("Sign in to Doubao (豆包)"), this);
    layout->addWidget(openDeepSeek);
    layout->addWidget(openDoubao);

    layout->addStretch(1);

    connect(m_apiKeyEdit, &QLineEdit::editingFinished, this,
            &AiConfigWidget::saveApiKey);
    connect(m_baseUrlEdit, &QLineEdit::editingFinished, this,
            &AiConfigWidget::saveBaseUrl);
    connect(m_modelEdit, &QLineEdit::editingFinished, this,
            &AiConfigWidget::saveModel);
    connect(m_chatEnabledCheck, &QCheckBox::toggled, this,
            &AiConfigWidget::onChatEnabledToggled);
    connect(openDeepSeek, &QPushButton::clicked, this,
            &AiConfigWidget::openDeepSeekWeb);
    connect(openDoubao, &QPushButton::clicked, this,
            &AiConfigWidget::openDoubaoWeb);

    updateComponents();
}

void AiConfigWidget::updateComponents()
{
    AiSettings& s = AiSettings::instance();
    m_chatEnabledCheck->setChecked(s.aiChatEnabled());
    m_apiKeyEdit->setText(s.apiKey());
    m_baseUrlEdit->setText(s.baseUrl());
    m_modelEdit->setText(s.model());

    const bool enabled = s.aiChatEnabled();
    m_apiKeyEdit->setEnabled(enabled);
    m_baseUrlEdit->setEnabled(enabled);
    m_modelEdit->setEnabled(enabled);

    if (!enabled) {
        m_statusLabel->setText(
          tr("AI Chat is disabled. Enable it to add the \"AI Chat\" tab and "
             "use the API transport. (Restart AIShot to apply the tab change.)"));
    } else if (s.isConfigured()) {
        m_statusLabel->setText(
          tr("API transport is configured. Drag the \"AI Chat\" tab to the "
             "leftmost position to use it as the default send target."));
    } else {
        m_statusLabel->setText(
          tr("No API key set yet. Enter an API key above to enable the "
             "\"AI Chat\" (API) transport."));
    }
}

void AiConfigWidget::onChatEnabledToggled(bool enabled)
{
    AiSettings::instance().setAiChatEnabled(enabled);
    updateComponents();
}

void AiConfigWidget::saveApiKey()
{
    const QString key = m_apiKeyEdit->text().trimmed();
    if (key.length() > 512) {
        m_statusLabel->setText(
          tr("API key is too long (max 512 characters). Not saved."));
        m_apiKeyEdit->setText(AiSettings::instance().apiKey());
        return;
    }
    AiSettings::instance().setApiKey(key);
    updateComponents();
}

void AiConfigWidget::saveBaseUrl()
{
    QString url = m_baseUrlEdit->text().trimmed();
    if (url.endsWith(QStringLiteral("/chat/completions"))) {
        url = url.left(url.length() -
                       QStringLiteral("/chat/completions").length());
    }
    // The API key is sent as a Bearer token to whatever endpoint is stored
    // here. Reject plaintext HTTP, userinfo tricks (https://good@evil) and
    // query strings so the credential cannot be redirected by a bad value.
    const QUrl parsed(url);
    const bool valid = parsed.isValid() &&
                       parsed.scheme() == QStringLiteral("https") &&
                       !parsed.host().isEmpty() &&
                       parsed.userInfo().isEmpty() &&
                       parsed.query().isEmpty();
    if (!valid) {
        m_statusLabel->setText(
          tr("Base URL must be a plain HTTPS endpoint without user info or "
             "query, e.g. https://api.deepseek.com. Not saved."));
        m_baseUrlEdit->setText(AiSettings::instance().baseUrl());
        return;
    }
    m_baseUrlEdit->setText(url);
    AiSettings::instance().setBaseUrl(url);
}

void AiConfigWidget::saveModel()
{
    AiSettings::instance().setModel(m_modelEdit->text().trimmed());
}

void AiConfigWidget::openDeepSeekWeb()
{
    QDesktopServices::openUrl(QUrl(QStringLiteral("https://chat.deepseek.com")));
}

void AiConfigWidget::openDoubaoWeb()
{
    QDesktopServices::openUrl(QUrl(QStringLiteral("https://www.doubao.com/chat/")));
}
