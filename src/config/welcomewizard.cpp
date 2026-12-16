// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "welcomewizard.h"

#include "ai/aiproviders.h"
#include "config/setshortcutwidget.h"
#include "rope/ropewindow.h"
#include "utils/confighandler.h"
#include "utils/globalvalues.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QIcon>
#include <QImageReader>
#include <QLabel>
#include <QMovie>
#include <QPushButton>
#include <QRadioButton>
#include <QStackedWidget>
#include <QStyle>
#include <QUrl>
#include <QVBoxLayout>

namespace {
const char* const kDoubaoId = "doubao";
const char* const kHotkeyName = "TAKE_SCREENSHOT";

// The tutorial is a 16:9 clip that has to fit the wizard's 512 px content
// column without making the dialog taller than a laptop screen.
constexpr int kTutorialMaxWidth = 512;
constexpr int kTutorialMaxHeight = 288;

// The AI button as it looks in the capture toolbar: a round button with the
// sparkle glyph. Inline in the steps text so a first-time user can match the
// sentence to the button; the marker it is inserted before is identical in
// every translation.
const char* const kAiSearchGlyph =
  R"(<img src=":/img/app/ai-search-button.svg" width="20" height="20" valign="middle">)";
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
    m_welcomePage = buildWelcomePage();
    m_pages->addWidget(m_welcomePage);
    m_ropePage = buildRopePage();
    m_pages->addWidget(m_ropePage);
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
            [this](int) {
                refreshFooter();
                // Do not keep decoding frames for a page nobody can see.
                if (m_tutorialMovie != nullptr) {
                    m_tutorialMovie->setPaused(m_pages->currentWidget() !=
                                               m_welcomePage);
                }
                if (m_ropeMovie != nullptr) {
                    m_ropeMovie->setPaused(m_pages->currentWidget() !=
                                           m_ropePage);
                }
            });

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

    QString stepsHtml =
      tr("<ol>"
         "<li>Press <b>%1</b> and drag to select an area.</li>"
         "<li>Click <b>AI 搜</b> in the toolbar.</li>"
         "<li>The screenshot is sent to DeepSeek or Doubao - keep chatting "
         "in the AIShot window.</li>"
         "</ol>")
        .arg(ConfigHandler()
               .shortcut(QString::fromLatin1(kHotkeyName))
               .toHtmlEscaped());
    // Draw the real toolbar glyph in front of the button's name: "AI 搜" means
    // nothing to somebody who has never seen the overlay. Injecting it into the
    // translated text (instead of changing the tr() source) keeps every
    // existing translation valid, because the marker is not translated.
    stepsHtml.replace(QStringLiteral("<b>AI 搜</b>"),
                      QString::fromUtf8(kAiSearchGlyph) +
                        QStringLiteral(" <b>AI 搜</b>"));

    auto* steps = new QLabel(stepsHtml, page);
    steps->setWordWrap(true);
    steps->setTextFormat(Qt::RichText);
    layout->addWidget(steps);

    if (QWidget* tutorial = buildTutorialSection()) {
        layout->addSpacing(4);
        layout->addWidget(tutorial, 0, Qt::AlignHCenter);
    }
    layout->addStretch(1);
    return page;
}

QWidget* WelcomeWizard::buildTutorialSection()
{
    // Animated GIF is the only format this packaging can show in-process: Qt
    // Multimedia is not part of the build, and spinning up a second WebView2
    // just for a seven second clip would cost more than the whole wizard.
    if (QWidget* gif = buildGifWidget(QStringLiteral("tutorial.gif"),
                                      &m_tutorialMovie)) {
        return gif;
    }

    // Only the MP4 exists: hand it to the system player. Not inline, but it
    // still shows the effect, and it keeps the installer free of Qt Multimedia.
    const QString mp4Path = mediaAsset(QStringLiteral("tutorial.mp4"));
    if (!mp4Path.isEmpty()) {
        auto* play = new QPushButton(tr("Play the demo video"));
        play->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
        play->setCursor(Qt::PointingHandCursor);
        connect(play, &QPushButton::clicked, this, [mp4Path]() {
            QDesktopServices::openUrl(QUrl::fromLocalFile(mp4Path));
        });
        return play;
    }
    return nullptr;
}

QWidget* WelcomeWizard::buildGifWidget(const QString& fileName,
                                       QMovie** movie)
{
    const QString gifPath = mediaAsset(fileName);
    if (gifPath.isEmpty()) {
        return nullptr;
    }
    QImageReader reader(gifPath);
    const QSize source = reader.size();
    // Only ever shrink: upscaling a GIF just makes it soft.
    QSize target = source.isValid() ? source
                                    : QSize(kTutorialMaxWidth, kTutorialMaxHeight);
    if (target.width() > kTutorialMaxWidth ||
        target.height() > kTutorialMaxHeight) {
        target = target.scaled(kTutorialMaxWidth,
                               kTutorialMaxHeight,
                               Qt::KeepAspectRatio);
    }
    auto* label = new QLabel();
    label->setFixedSize(target);
    label->setAlignment(Qt::AlignCenter);
    auto* player = new QMovie(gifPath, QByteArray(), label);
    if (!player->isValid()) {
        delete player;
        return nullptr;
    }
    player->setScaledSize(target);
    label->setMovie(player);
    if (movie != nullptr) {
        *movie = player;
    }
    player->start();
    return label;
}

QWidget* WelcomeWizard::buildRopePage()
{
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto* title = new QLabel(tr("<h2>Keep a shot on the rope</h2>"), page);
    layout->addWidget(title);

    auto* intro = new QLabel(
      tr("The rope holds your screenshots at the top of the screen, always "
         "within reach."),
      page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* steps = new QLabel(
      tr("<ol>"
         "<li>Click <b>↑</b> in the toolbar and the shot flies onto the "
         "rope.</li>"
         "<li>Or pin the shot first, then drag the picture up to the "
         "rope.</li>"
         "</ol>"),
      page);
    steps->setWordWrap(true);
    steps->setTextFormat(Qt::RichText);
    layout->addWidget(steps);

    m_ropeCheck = new QCheckBox(tr("Enable the rope"), page);
    m_ropeCheck->setChecked(
      ConfigHandler().value(QStringLiteral("ropeEnabled")).toBool());
    connect(m_ropeCheck, &QCheckBox::toggled, this, [](bool checked) {
        ConfigHandler().setValue(QStringLiteral("ropeEnabled"), checked);
        RopeWindow::instance()->applySettings();
    });
    layout->addWidget(m_ropeCheck);

    if (QWidget* gif =
          buildGifWidget(QStringLiteral("rope.gif"), &m_ropeMovie)) {
        layout->addSpacing(4);
        layout->addWidget(gif, 0, Qt::AlignHCenter);
    }
    layout->addStretch(1);
    return page;
}

QString WelcomeWizard::mediaAsset(const QString& fileName) const
{
    // Embedded resource first (if the build ever ships one), then a media folder
    // next to the executable - that is what the installer and the portable
    // package lay out.
    const QString resourcePath = QStringLiteral(":/media/") + fileName;
    if (QFile::exists(resourcePath)) {
        return resourcePath;
    }
    const QString filePath =
      QDir(QCoreApplication::applicationDirPath() + QStringLiteral("/media"))
        .filePath(fileName);
    if (QFile::exists(filePath)) {
        return filePath;
    }
    return QString();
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
      tr("In the AI Search window, screenshots are sent to the AI on the far "
         "left. You can drag the AI tabs left or right at any time to change "
         "the default AI."),
      page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    m_providerGroup = new QButtonGroup(page);
    m_providerGroup->setExclusive(true);
    const QVector<AiProviderSpec> providers = ai::allProviders();
    const QString configured = ConfigHandler().defaultAiProvider();
    QString toCheck = configured;
    bool configuredExists = false;
    for (const AiProviderSpec& spec : providers) {
        if (spec.id == configured) {
            configuredExists = true;
            break;
        }
    }
    if (!configuredExists) {
        toCheck = QStringLiteral("doubao");
    }
    bool checkedAny = false;
    for (const AiProviderSpec& spec : providers) {
        const QString label = spec.id == QStringLiteral("doubao")
                                ? tr("Doubao (豆包)")
                                : spec.name;
        auto* radio = new QRadioButton(label, page);
        radio->setProperty("providerId", spec.id);
        radio->setProperty("providerName", label);
        radio->setToolTip(spec.url);
        m_providerGroup->addButton(radio);
        m_providerRadios.append(radio);
        layout->addWidget(radio);
        if (spec.id == toCheck && !checkedAny) {
            radio->setChecked(true);
            checkedAny = true;
        }
    }
    if (!checkedAny && !m_providerRadios.isEmpty()) {
        m_providerRadios.first()->setChecked(true);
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
        updateHotkeyLabel();
    });

    connect(m_signInButton, &QPushButton::clicked, this, [this]() {
        emit signInRequested(selectedProviderId());
    });
    // Keep the button label in sync with the radio buttons on the previous
    // page, even when the user steps forward and back.
    for (QRadioButton* radio : m_providerRadios) {
        connect(radio, &QRadioButton::toggled, this, [this](bool) {
            refreshFooter();
        });
    }

    layout->addStretch(1);
    return page;
}

// ---------------------------------------------------------------------------
// Behaviour
// ---------------------------------------------------------------------------

QString WelcomeWizard::selectedProviderId() const
{
    for (QRadioButton* radio : m_providerRadios) {
        if (radio != nullptr && radio->isChecked()) {
            return radio->property("providerId").toString();
        }
    }
    const QString configured = ConfigHandler().defaultAiProvider();
    return configured.isEmpty() ? QString::fromLatin1(kDoubaoId) : configured;
}

QString WelcomeWizard::selectedProviderName() const
{
    for (QRadioButton* radio : m_providerRadios) {
        if (radio != nullptr && radio->isChecked()) {
            return radio->property("providerName").toString();
        }
    }
    return QStringLiteral("DeepSeek");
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
