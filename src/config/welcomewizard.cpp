// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "welcomewizard.h"

#include "config/setshortcutwidget.h"
#include "rope/ropewindow.h"
#include "utils/confighandler.h"
#include "utils/globalvalues.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QImageReader>
#include <QLabel>
#include <QMovie>
#include <QPixmap>
#include <QPushButton>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace {
const char* const kHotkeyName = "TAKE_SCREENSHOT";

// Inline media has to fit the wizard's 512 px content column without making
// the dialog taller than a laptop screen.
constexpr int kGifMaxWidth = 512;
constexpr int kGifMaxHeight = 288;
// The AI settings screenshot is a 1000x680 window capture; shrink it further so
// the AI page keeps the same height as the pages with a 16:9 GIF.
constexpr int kScreenshotMaxWidth = 440;
constexpr int kScreenshotMaxHeight = 300;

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

// A soft rounded panel that reads well on both light and dark themes: a
// translucent neutral fill instead of hard-coded colours.
QFrame* makeCard(QWidget* parent)
{
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("wizardCard"));
    card->setStyleSheet(QStringLiteral(
      "QFrame#wizardCard { background-color: rgba(127, 127, 127, 20);"
      " border: 1px solid rgba(127, 127, 127, 55); border-radius: 10px; }"));
    return card;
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
    m_aiPage = buildAiPage();
    m_pages->addWidget(m_aiPage);
    m_translatePage = buildTranslatePage();
    m_pages->addWidget(m_translatePage);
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
                if (m_translateMovie != nullptr) {
                    m_translateMovie->setPaused(current != m_translatePage);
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

    // Steps and the capture hotkey share one card: the hotkey is the very first
    // step, and it can be changed right next to it.
    auto* stepsCard = makeCard(page);
    auto* stepsLayout = new QVBoxLayout(stepsCard);
    stepsLayout->setContentsMargins(16, 12, 16, 12);
    stepsLayout->setSpacing(8);

    m_stepsLabel = new QLabel(stepsCard);
    m_stepsLabel->setWordWrap(true);
    m_stepsLabel->setTextFormat(Qt::RichText);
    stepsLayout->addWidget(m_stepsLabel);

    auto* hotkeyRow = new QHBoxLayout();
    hotkeyRow->setSpacing(8);
    auto* hotkeyTitle = new QLabel(tr("Capture hotkey:"), stepsCard);
    m_hotkeyValue = new QLabel(stepsCard);
    m_hotkeyValue->setStyleSheet(QStringLiteral("font-weight: 600;"));
    auto* changeButton = new QPushButton(tr("Change..."), stepsCard);
    changeButton->setCursor(Qt::PointingHandCursor);
    hotkeyRow->addWidget(hotkeyTitle);
    hotkeyRow->addWidget(m_hotkeyValue);
    hotkeyRow->addStretch(1);
    hotkeyRow->addWidget(changeButton);
    stepsLayout->addLayout(hotkeyRow);
    layout->addWidget(stepsCard);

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

    // The toolbar entries a first-time user would otherwise have to discover by
    // hovering, plus the note that their number and order are configurable.
    auto* toolsCard = makeCard(page);
    auto* toolsLayout = new QVBoxLayout(toolsCard);
    toolsLayout->setContentsMargins(16, 12, 16, 12);
    toolsLayout->setSpacing(8);

    auto* toolsCaption = new QLabel(tr("Also in the toolbar:"), toolsCard);
    toolsLayout->addWidget(toolsCaption);
    toolsLayout->addWidget(buildToolStrip(toolsCard));

    auto* settingsRow = new QHBoxLayout();
    settingsRow->setSpacing(10);
    auto* buttonsNote = new QLabel(
      tr("The number and position of toolbar buttons can be adjusted in "
         "Settings."),
      toolsCard);
    buttonsNote->setWordWrap(true);
    auto* settingsButton = new QPushButton(tr("Open Settings"), toolsCard);
    settingsButton->setCursor(Qt::PointingHandCursor);
    settingsButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    settingsRow->addWidget(buttonsNote, 1);
    settingsRow->addWidget(settingsButton, 0, Qt::AlignVCenter);
    toolsLayout->addLayout(settingsRow);
    layout->addWidget(toolsCard);

    connect(settingsButton,
            &QPushButton::clicked,
            this,
            &WelcomeWizard::settingsRequested);

    layout->addStretch(1);
    return page;
}

QWidget* WelcomeWizard::buildToolStrip(QWidget* parent)
{
    // A compact row of the toolbar entries: real glyphs plus their short names.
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
    auto* strip = new QWidget(parent);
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
                                    : QSize(kGifMaxWidth, kGifMaxHeight);
    if (target.width() > kGifMaxWidth || target.height() > kGifMaxHeight) {
        target = target.scaled(kGifMaxWidth,
                               kGifMaxHeight,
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

QWidget* WelcomeWizard::buildScreenshotWidget(const QString& fileName)
{
    const QString imagePath = mediaAsset(fileName);
    if (imagePath.isEmpty()) {
        return nullptr;
    }
    const QPixmap source(imagePath);
    if (source.isNull()) {
        return nullptr;
    }
    QSize target = source.size();
    if (target.width() > kScreenshotMaxWidth ||
        target.height() > kScreenshotMaxHeight) {
        target = target.scaled(kScreenshotMaxWidth,
                               kScreenshotMaxHeight,
                               Qt::KeepAspectRatio);
    }
    auto* label = new QLabel();
    label->setFixedSize(target);
    label->setAlignment(Qt::AlignCenter);
    label->setPixmap(source.scaled(target,
                                   Qt::KeepAspectRatio,
                                   Qt::SmoothTransformation));
    label->setStyleSheet(QStringLiteral(
      "border: 1px solid rgba(127, 127, 127, 90); border-radius: 8px;"));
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
    // Embedded resource first, then a media folder next to the executable -
    // that is what the installer and the portable package lay out.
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

QWidget* WelcomeWizard::buildAiPage()
{
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto* title =
      new QLabel(tr("<h2>Customise the AI you use</h2>"), page);
    layout->addWidget(title);

    auto* card = makeCard(page);
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(16, 12, 16, 12);
    cardLayout->setSpacing(8);

    auto* body = new QLabel(
      tr("<p>Open <b>Settings → AI</b> to choose which AI receives your "
         "screenshots: pick Doubao, DeepSeek or a website you add yourself, "
         "set a question to send with every screenshot, and decide whether the "
         "screenshot is sent automatically.</p>"
         "<p>To use your own AI, enter a name and the website address (for "
         "example <code>https://chat.example.com</code>) and click <b>Add</b>. "
         "The new site gets its own tab in the AI window and becomes the "
         "default; drag the tabs left or right in the AI window to change the "
         "default — the leftmost tab always receives the screenshot. Open a "
         "site once to sign in; the session is remembered, and AIShot tries "
         "several ways to attach the screenshot until one works.</p>"),
      card);
    body->setWordWrap(true);
    body->setTextFormat(Qt::RichText);
    cardLayout->addWidget(body);
    layout->addWidget(card);

    if (QWidget* shot = buildScreenshotWidget(QStringLiteral("ai-settings.png"))) {
        layout->addSpacing(2);
        layout->addWidget(shot, 0, Qt::AlignHCenter);
    }

    auto* buttonRow = new QHBoxLayout();
    buttonRow->addStretch(1);
    auto* aiSettingsButton = new QPushButton(tr("Open AI settings"), page);
    aiSettingsButton->setCursor(Qt::PointingHandCursor);
    buttonRow->addWidget(aiSettingsButton);
    buttonRow->addStretch(1);
    layout->addLayout(buttonRow);
    connect(aiSettingsButton,
            &QPushButton::clicked,
            this,
            &WelcomeWizard::aiSettingsRequested);

    layout->addStretch(1);
    return page;
}

// ---------------------------------------------------------------------------
// Behaviour
// ---------------------------------------------------------------------------

QString WelcomeWizard::stepsHtml() const
{
    QString html =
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
    html.replace(QStringLiteral("<b>AI 搜</b>"),
                 QString::fromUtf8(kAiSearchGlyph) +
                   QStringLiteral(" <b>AI 搜</b>"));
    return html;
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
    if (m_backButton == nullptr || m_nextButton == nullptr ||
        m_pages == nullptr) {
        return;
    }
    const int index = m_pages->currentIndex();
    m_backButton->setVisible(index > 0);
    m_nextButton->setText(index >= m_pages->count() - 1
                            ? tr("Start using AIShot")
                            : tr("Next"));
}

void WelcomeWizard::updateHotkeyLabel()
{
    if (m_hotkeyValue != nullptr) {
        const QString keys =
          ConfigHandler().shortcut(QString::fromLatin1(kHotkeyName));
        m_hotkeyValue->setText(keys.isEmpty() ? tr("not set") : keys);
    }
    if (m_stepsLabel != nullptr) {
        m_stepsLabel->setText(stepsHtml());
    }
}

void WelcomeWizard::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    updateHotkeyLabel();
    refreshFooter();
}
