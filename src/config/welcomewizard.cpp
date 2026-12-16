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
#include <QPixmap>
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

QString toolGlyph(const char* fileName, int size = 18)
{
    return QStringLiteral("<img src=\":/img/material/black/%1.svg\" "
                          "width=\"%2\" height=\"%2\" valign=\"middle\"> ")
      .arg(QLatin1String(fileName), QString::number(size));
}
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
    m_pages->addWidget(buildProviderPage());
    m_pages->addWidget(buildSignInPage());
    m_translatePage = buildTranslatePage();
    m_pages->addWidget(m_translatePage);
    m_scrollPage = buildScrollPage();
    m_pages->addWidget(m_scrollPage);
    m_ropePage = buildPinRopePage();
    m_pages->addWidget(m_ropePage);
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
                const QWidget* current = m_pages->currentWidget();
                if (m_tutorialMovie != nullptr) {
                    m_tutorialMovie->setPaused(current != m_welcomePage);
                }
                if (m_translateMovie != nullptr) {
                    m_translateMovie->setPaused(current != m_translatePage);
                }
                if (m_scrollMovie != nullptr) {
                    m_scrollMovie->setPaused(current != m_scrollPage);
                }
                if (m_ropeMovie != nullptr) {
                    m_ropeMovie->setPaused(current != m_ropePage);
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
         "<li>The screenshot goes to your AI - keep chatting in the AIShot "
         "window.</li>"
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

    auto* toolsCaption = new QLabel(tr("Also in the toolbar:"), page);
    layout->addSpacing(2);
    layout->addWidget(toolsCaption);
    layout->addWidget(buildToolStrip());

    if (QWidget* tutorial = buildTutorialSection()) {
        layout->addSpacing(4);
        layout->addWidget(tutorial, 0, Qt::AlignHCenter);
    }
    layout->addStretch(1);
    return page;
}

QWidget* WelcomeWizard::buildToolStrip()
{
    // A compact row of the toolbar entries a first-time user would otherwise
    // have to discover by hovering: real glyphs plus their short names.
    struct Entry
    {
        const char* icon;
        const char* label;
    };
    const Entry entries[] = {
        { ":/img/app/ai-search-button.svg", QT_TR_NOOP("AI Search") },
        { ":/img/material/black/translate.svg", QT_TR_NOOP("Translate") },
        { ":/img/material/black/ocr.svg", QT_TR_NOOP("Text recognition") },
        { ":/img/material/black/scroll-down.svg", QT_TR_NOOP("Scroll capture") },
        { ":/img/material/black/pin.svg", QT_TR_NOOP("Pin") },
        { ":/img/material/black/move_up.svg", QT_TR_NOOP("Rope") },
    };
    auto* strip = new QWidget();
    auto* row = new QHBoxLayout(strip);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(2);
    for (const Entry& entry : entries) {
        auto* cell = new QWidget(strip);
        auto* column = new QVBoxLayout(cell);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(2);
        auto* glyph = new QLabel(cell);
        glyph->setPixmap(QIcon(QString::fromLatin1(entry.icon)).pixmap(24, 24));
        glyph->setAlignment(Qt::AlignCenter);
        auto* name = new QLabel(tr(entry.label), cell);
        name->setAlignment(Qt::AlignCenter);
        column->addWidget(glyph);
        column->addWidget(name);
        row->addWidget(cell, 1, Qt::AlignTop);
    }
    return strip;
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

QWidget* WelcomeWizard::buildTranslatePage()
{
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto* title =
      new QLabel(tr("<h2>Translate and extract text</h2>"), page);
    layout->addWidget(title);

    auto* intro = new QLabel(
      tr("Two toolbar buttons work on the selected area - nothing has to be "
         "saved first."),
      page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* body = new QLabel(
      tr("<p>%1 <b>Translate</b> — the translation is drawn in place over the "
         "original text. Common directions are detected automatically "
         "(Chinese ↔ English, Japanese → Chinese); set a fixed direction or "
         "enable auto-translate after capture in Settings → Translation.</p>"
         "<p>%2 <b>Text recognition</b> — a panel opens on the right with the "
         "recognized text; copy everything with one click.</p>")
        .arg(toolGlyph("translate"), toolGlyph("ocr")),
      page);
    body->setWordWrap(true);
    body->setTextFormat(Qt::RichText);
    layout->addWidget(body);

    auto* privacy = new QLabel(
      tr("Both run locally by default: the screenshot and the recognized text "
         "stay on this PC. In Settings → Translation you can switch translation "
         "to the DeepSeek API - OCR stays local and only the recognized text "
         "is sent."),
      page);
    privacy->setWordWrap(true);
    layout->addWidget(privacy);

    if (QWidget* gif = buildGifWidget(QStringLiteral("translate.gif"),
                                      &m_translateMovie)) {
        layout->addSpacing(4);
        layout->addWidget(gif, 0, Qt::AlignHCenter);
    }
    layout->addStretch(1);
    return page;
}

QWidget* WelcomeWizard::buildScrollPage()
{
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto* title =
      new QLabel(tr("<h2>Capture a long scrolling page</h2>"), page);
    layout->addWidget(title);

    auto* intro = new QLabel(
      tr("Stitch a web page or document taller than the screen into one long "
         "image."),
      page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* steps = new QLabel(
      tr("<ol>"
         "<li>Capture and select the area to scroll (keep the selection "
         "inside one monitor).</li>"
         "<li>Click <b>Scroll capture</b> in the toolbar (%1).</li>"
         "<li>Use the mouse wheel inside the area to scroll up or down and "
         "AIShot stitches each step; or switch the control bar to auto to let "
         "AIShot scroll.</li>"
         "<li>Click <b>Finish</b> to get the long image: copy it or save as "
         "PNG. The control bar shows a live preview and keeps fixed top and "
         "bottom bars once.</li>"
         "</ol>")
        .arg(toolGlyph("scroll-down")),
      page);
    steps->setWordWrap(true);
    steps->setTextFormat(Qt::RichText);
    layout->addWidget(steps);

    auto* tip = new QLabel(
      tr("Tip: keep the pointer outside the selection while scrolling so hover "
         "highlights are not stitched in. If a frame cannot be matched, AIShot "
         "keeps what it already has - scroll a little slower and continue."),
      page);
    tip->setWordWrap(true);
    layout->addWidget(tip);

    if (QWidget* gif = buildGifWidget(QStringLiteral("scroll.gif"),
                                      &m_scrollMovie)) {
        layout->addSpacing(4);
        layout->addWidget(gif, 0, Qt::AlignHCenter);
    }
    layout->addStretch(1);
    return page;
}

QWidget* WelcomeWizard::buildPinRopePage()
{
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto* title =
      new QLabel(tr("<h2>Keep a shot within reach</h2>"), page);
    layout->addWidget(title);

    auto* intro = new QLabel(
      tr("Pin a screenshot on the desktop while you work, or hang it on the "
         "rope at the top of the screen."),
      page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* body = new QLabel(
      tr("<p>%1 <b>Pin</b> — click <b>Pin</b> in the toolbar to stick the shot "
         "on the desktop. Drag to move it, drag any edge to resize, and use "
         "the pin button on its title bar to keep it on top.</p>"
         "<p>%2 <b>Rope</b> — click <b>Hang on rope</b> and the shot flies "
         "onto the rope at the top of the screen. Move the pointer to the top "
         "edge to pull the rope down; single-click a card to open it, "
         "double-click to copy it, or drag it into any chat window. Use the "
         "switch below to turn the rope on or off.</p>")
        .arg(toolGlyph("pin"), toolGlyph("move_up")),
      page);
    body->setWordWrap(true);
    body->setTextFormat(Qt::RichText);
    layout->addWidget(body);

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

    auto* customHint = new QLabel(
      tr("Want another AI? Add any chat website in Settings → AI. A newly "
         "added site starts on the left as the default, and you sign in to it "
         "once on the next page."),
      page);
    customHint->setWordWrap(true);
    layout->addWidget(customHint);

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
      tr("You sign in to the selected AI website once inside the AIShot "
         "window. The session is remembered, so later screenshots reuse it."),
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
