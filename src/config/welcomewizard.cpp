// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "welcomewizard.h"

#include "config/setshortcutwidget.h"
#include "utils/confighandler.h"
#include "utils/globalvalues.h"

#include <QCoreApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace {
const char* const kDeepSeekId = "deepseek";
const char* const kDoubaoId = "doubao";
const char* const kHotkeyName = "TAKE_SCREENSHOT";
} // namespace

WelcomeWizard::WelcomeWizard(QWidget* parent)
  : QDialog(parent)
{
    setWindowTitle(tr("Getting started"));
    setWindowIcon(QIcon(GlobalValues::iconPath()));
    setMinimumWidth(560);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 20, 24, 16);
    layout->setSpacing(12);

    m_pages = new QStackedWidget(this);
    m_pages->addWidget(buildWelcomePage());
    m_pages->addWidget(buildProviderPage());
    m_pages->addWidget(buildSignInPage());
    layout->addWidget(m_pages, 1);

    auto* footer = new QHBoxLayout();
    footer->setSpacing(8);
    m_skipButton = new QPushButton(tr("Skip"), this);
    m_skipButton->setFlat(true);
    footer->addWidget(m_skipButton);
    footer->addStretch(1);
    m_backButton = new QPushButton(tr("Back"), this);
    m_nextButton = new QPushButton(tr("Next"), this);
    m_nextButton->setDefault(true);
    footer->addWidget(m_backButton);
    footer->addWidget(m_nextButton);
    layout->addLayout(footer);

    connect(m_skipButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_backButton, &QPushButton::clicked, this, &WelcomeWizard::goBack);
    connect(m_nextButton, &QPushButton::clicked, this, &WelcomeWizard::goNext);
    connect(m_pages, &QStackedWidget::currentChanged, this,
            [this](int) { refreshFooter(); });

    refreshFooter();
    updateHotkeyLabel();
}

// ---------------------------------------------------------------------------
// Pages
// ---------------------------------------------------------------------------

QWidget* WelcomeWizard::buildWelcomePage()
{
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto* title = new QLabel(tr("<h2>Welcome to AIShot</h2>"), page);
    layout->addWidget(title);

    auto* intro = new QLabel(
      tr("Take a screenshot and ask an AI about it, without leaving the "
         "screen. The answer comes back in the same page you already use, so "
         "you can keep asking follow-up questions."),
      page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* steps = new QLabel(
      tr("<ol>"
         "<li>Press <b>%1</b> and drag to select an area.</li>"
         "<li>Click <b>AI 搜</b> in the toolbar.</li>"
         "<li>The screenshot is sent to DeepSeek or Doubao - keep chatting "
         "in the AIShot window.</li>"
         "</ol>")
        .arg(ConfigHandler().shortcut(QString::fromLatin1(kHotkeyName))
               .toHtmlEscaped()),
      page);
    steps->setWordWrap(true);
    steps->setTextFormat(Qt::RichText);
    layout->addWidget(steps);
    layout->addStretch(1);
    return page;
}

QWidget* WelcomeWizard::buildProviderPage()
{
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto* title =
      new QLabel(tr("<h2>Which AI should get your screenshots?</h2>"), page);
    layout->addWidget(title);

    auto* intro = new QLabel(
      tr("Screenshots are sent to this service by default. You can still "
         "switch tabs at any time, and change this later in the "
         "configuration window."),
      page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    m_deepSeekRadio = new QRadioButton(tr("DeepSeek"), page);
    m_doubaoRadio = new QRadioButton(tr("Doubao (豆包)"), page);
    layout->addWidget(m_deepSeekRadio);
    layout->addWidget(m_doubaoRadio);

    const QString configured = ConfigHandler().defaultAiProvider();
    if (configured == QString::fromLatin1(kDoubaoId)) {
        m_doubaoRadio->setChecked(true);
    } else {
        m_deepSeekRadio->setChecked(true);
    }

    layout->addStretch(1);
    return page;
}

QWidget* WelcomeWizard::buildSignInPage()
{
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto* title = new QLabel(tr("<h2>Sign in and check your hotkey</h2>"), page);
    layout->addWidget(title);

    auto* intro = new QLabel(
      tr("AIShot uses the official web pages, so you sign in once inside the "
         "AIShot window. The session is remembered for the next screenshots."),
      page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    m_signInButton = new QPushButton(page);
    layout->addWidget(m_signInButton);

    m_signInHint = new QLabel(
      tr("You can close the AIShot window after signing in; the next "
         "screenshot reuses the same session."),
      page);
    m_signInHint->setWordWrap(true);
    layout->addWidget(m_signInHint);

    auto* hotkeyRow = new QHBoxLayout();
    auto* hotkeyTitle = new QLabel(tr("Capture hotkey:"), page);
    m_hotkeyValue = new QLabel(page);
    auto* changeButton = new QPushButton(tr("Change..."), page);
    hotkeyRow->addWidget(hotkeyTitle);
    hotkeyRow->addWidget(m_hotkeyValue);
    hotkeyRow->addStretch(1);
    hotkeyRow->addWidget(changeButton);
    layout->addSpacing(6);
    layout->addLayout(hotkeyRow);

    connect(changeButton, &QPushButton::clicked, this, [this]() {
        SetShortcutDialog dialog(this, QString::fromLatin1(kHotkeyName));
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        const QKeySequence keys = dialog.shortcut();
        if (keys.isEmpty()) {
            return;
        }
        ConfigHandler().setShortcut(QString::fromLatin1(kHotkeyName),
                                    keys.toString());
        // Alt+A is only claimed when the takeover is enabled; picking it here
        // means the user wants exactly that.
        if (keys == QKeySequence(QStringLiteral("Alt+A"))) {
            ConfigHandler().setTakeoverAltA(true);
        }
        updateHotkeyLabel();
    });

    connect(m_signInButton, &QPushButton::clicked, this, [this]() {
        emit signInRequested(selectedProviderId());
    });
    // Keep the button label in sync with the radio buttons on the previous
    // page, even when the user steps forward and back.
    connect(m_deepSeekRadio, &QRadioButton::toggled, this, [this](bool) {
        refreshFooter();
    });
    connect(m_doubaoRadio, &QRadioButton::toggled, this, [this](bool) {
        refreshFooter();
    });

    layout->addStretch(1);
    return page;
}

// ---------------------------------------------------------------------------
// Behaviour
// ---------------------------------------------------------------------------

QString WelcomeWizard::selectedProviderId() const
{
    return m_doubaoRadio != nullptr && m_doubaoRadio->isChecked()
             ? QString::fromLatin1(kDoubaoId)
             : QString::fromLatin1(kDeepSeekId);
}

QString WelcomeWizard::selectedProviderName() const
{
    return m_doubaoRadio != nullptr && m_doubaoRadio->isChecked()
             ? tr("Doubao (豆包)")
             : QStringLiteral("DeepSeek");
}

void WelcomeWizard::goNext()
{
    const int index = m_pages->currentIndex();
    if (index >= m_pages->count() - 1) {
        accept();
        return;
    }
    m_pages->setCurrentIndex(index + 1);
}

void WelcomeWizard::goBack()
{
    const int index = m_pages->currentIndex();
    if (index > 0) {
        m_pages->setCurrentIndex(index - 1);
    }
}

void WelcomeWizard::refreshFooter()
{
    // The pages (and their radio buttons) are built before the footer exists,
    // and selecting a radio already emits toggled - guard against that.
    if (m_backButton == nullptr || m_nextButton == nullptr ||
        m_pages == nullptr) {
        return;
    }
    const int index = m_pages->currentIndex();
    m_backButton->setVisible(index > 0);
    m_nextButton->setText(index >= m_pages->count() - 1
                            ? tr("Start using AIShot")
                            : tr("Next"));
    if (m_signInButton != nullptr) {
        m_signInButton->setText(
          tr("Open %1 and sign in").arg(selectedProviderName()));
    }
}

void WelcomeWizard::updateHotkeyLabel()
{
    if (m_hotkeyValue == nullptr) {
        return;
    }
    const QString keys =
      ConfigHandler().shortcut(QString::fromLatin1(kHotkeyName));
    m_hotkeyValue->setText(keys.isEmpty() ? tr("not set") : keys);
}

void WelcomeWizard::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    updateHotkeyLabel();
    refreshFooter();
}
