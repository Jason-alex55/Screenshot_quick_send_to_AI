// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "welcomewizard.h"

#include "config/setshortcutwidget.h"
#include "config/settingsswitch.h"
#include "widgets/capture/capturetoolbutton.h"
#include <QPainter>
#include "utils/uitheme.h"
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
#include <QPushButton>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace {
const char* const kHotkeyName = "TAKE_SCREENSHOT";

constexpr int kWizardWidth = 560;
constexpr int kContentMarginH = 24;
constexpr int kContentMarginTop = 20;
constexpr int kContentMarginBottom = 16;
constexpr int kOuterSpacing = 12;

// The rope demo GIF fills the media slot on the second page. Capping it at
// 340x191 keeps that page close to the natural height of the welcome page, so
// both pages share one comfortable fixed dialog height without a large empty
// area.
constexpr int kGifMaxWidth = 340;
constexpr int kGifMaxHeight = 191;

// The AI button as it looks in the capture toolbar: a round button with the
// sparkle glyph. Inline in the steps text so a first-time user can match the
// sentence to the button; the marker it is inserted before is identical in
// every translation.
const char* const kAiSearchGlyph =
  R"(<img src=":/img/app/ai-search-button.svg" width="20" height="20" valign="middle">)";

QString toolGlyph(const char* fileName, int size = 18)
{
    return QStringLiteral("<img src=\":/img/material/%3/%1.svg\" "
                          "width=\"%2\" height=\"%2\" valign=\"middle\"> ")
      .arg(QLatin1String(fileName), QString::number(size),
           UiTheme::instance().dark ? "white" : "black");
}

QFrame* makeCard(QWidget* parent)
{
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("wizardCard"));
    return card;
}
} // namespace

WelcomeWizard::WelcomeWizard(QWidget* parent)
  : QDialog(parent)
{
    setWindowTitle(tr("Getting started"));
    UiTheme::instance().bindStyle(this, QStringLiteral(
      "QDialog{background:palette(window);color:palette(text);}"
      "QFrame#wizardCard{background:palette(base);border:none;border-radius:19px;}"
      "QPushButton{padding:6px 14px;color:palette(text);background:palette(alternate-base);"
      "border:1px solid transparent;border-radius:14px;}"
      "QPushButton:flat{background:transparent;}"
      "QPushButton:hover{background:%TINT%;}"
      "QPushButton:focus{border-color:palette(highlight);}"
      "QPushButton:default{background:%MAIN%;color:%ON_MAIN%;font-weight:600;}"
      "QPushButton:pressed{background:palette(mid);color:palette(text);}"));
    connect(&UiTheme::instance(), &UiTheme::changed,
            this, &WelcomeWizard::updateHotkeyLabel);
    setWindowIcon(QIcon(GlobalValues::iconPath()));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(kContentMarginH,
                               kContentMarginTop,
                               kContentMarginH,
                               kContentMarginBottom);
    layout->setSpacing(kOuterSpacing);

    m_pages = new QStackedWidget(this);
    m_welcomePage = buildWelcomePage();
    m_pages->addWidget(m_welcomePage);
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

    // Both pages get the same rectangle. The fixed height is the height the
    // taller page needs at the content width, so switching pages never
    // resizes the dialog and neither page ends in a big empty area.
    const int contentWidth = kWizardWidth - 2 * kContentMarginH;
    auto requiredHeight = [contentWidth](QWidget* page) {
        const int h = page->heightForWidth(contentWidth);
        return h >= 0 ? h : page->sizeHint().height();
    };
    const int pageHeight =
      qMax(requiredHeight(m_welcomePage), requiredHeight(m_ropePage));
    const int footerHeight =
      qMax(m_nextButton->sizeHint().height(), m_skipButton->sizeHint().height());
    setFixedSize(kWizardWidth,
                 kContentMarginTop + pageHeight + kOuterSpacing + footerHeight +
                   kContentMarginBottom);

    connect(m_skipButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_backButton, &QPushButton::clicked, this, &WelcomeWizard::goBack);
    connect(m_nextButton, &QPushButton::clicked, this, &WelcomeWizard::goNext);
    connect(m_pages, &QStackedWidget::currentChanged, this,
            [this](int) {
                refreshFooter();
                // Do not keep decoding frames for a page nobody can see.
                if (m_ropeMovie != nullptr) {
                    m_ropeMovie->setPaused(m_pages->currentWidget() != m_ropePage);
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
      tr("Take a screenshot and ask an AI right on screen — the chat stays in "
         "the page you already use."),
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
    // hovering, plus the note that their number and order are configurable and
    // the shortcut into Settings from the taskbar tray icon.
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

    auto* trayHint = new QLabel(
      tr("Right-click the tray icon in the taskbar to open Settings."),
      toolsCard);
    trayHint->setWordWrap(true);
    toolsLayout->addWidget(trayHint);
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
        CaptureTool::Type type;
        const char* label;
    };
    const Entry entries[] = {
        { CaptureTool::TYPE_AISEARCH, QT_TR_NOOP("AI Search") },
        { CaptureTool::TYPE_TRANSLATE, QT_TR_NOOP("Translate") },
        { CaptureTool::TYPE_TEXT_OCR, QT_TR_NOOP("Text recognition") },
        { CaptureTool::TYPE_SCROLL, QT_TR_NOOP("Scroll capture") },
        { CaptureTool::TYPE_PIN, QT_TR_NOOP("Pin") },
        { CaptureTool::TYPE_HANGROPE, QT_TR_NOOP("Rope") },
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
        const auto refresh = [glyph, type = entry.type] {
            QPixmap tile(48, 48);
            tile.setDevicePixelRatio(2);
            tile.fill(Qt::transparent);
            QPainter painter(&tile);
            painter.setRenderHint(QPainter::Antialiasing);
            const auto& theme = UiTheme::instance();
            painter.setPen(type == CaptureTool::TYPE_AISEARCH ? theme.accent : theme.text);
            CaptureToolButton::drawGlyph(painter, type);
            painter.end();
            glyph->setPixmap(tile);
        };
        connect(&UiTheme::instance(), &UiTheme::changed, glyph, refresh);
        refresh();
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
      tr("Pin a shot on the desktop, or hang it on the rope at the top of the "
         "screen."),
      page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* body = new QLabel(
      tr("<p>%1 <b>Pin</b> — click <b>Pin</b> in the toolbar; drag to move, "
         "drag an edge to resize, click the title-bar pin to stay on top.</p>"
         "<p>%2 <b>Rope</b> — click <b>Hang on rope</b>; move the pointer to "
         "the top edge to pull the rope down, double-click a card to copy, "
         "or drag it into a chat window.</p>")
        .arg(toolGlyph("pin"), toolGlyph("move_up")),
      page);
    body->setWordWrap(true);
    body->setTextFormat(Qt::RichText);
    layout->addWidget(body);

    m_ropeCheck = new SettingsSwitch(tr("Enable the rope"), page);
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
        // Last page: finish the guide and open Settings.
        emit finishAndOpenSettingsRequested();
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
                            ? tr("Open the settings window")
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
