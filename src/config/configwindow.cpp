// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "configwindow.h"
#include "config/aiconfigwidget.h"
#include "translate/translateconfigwidget.h"
#include "config/configresolver.h"
#include "config/filenameeditor.h"
#include "config/generalconf.h"
#include "config/shortcutswidget.h"
#include "config/uicoloreditor.h"
#include "config/visualseditor.h"
#include "utils/uitheme.h"
#include "utils/selectionpill.h"
#include <QPainter>
#include "utils/confighandler.h"
#include "utils/globalvalues.h"
#include "utils/pathinfo.h"

#include <QButtonGroup>
#include <QFile>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
constexpr int kSidebarWidth = 204;

QString translucent(const QColor& color, int alpha)
{
    return QStringLiteral("rgba(%1, %2, %3, %4)")
      .arg(color.red())
      .arg(color.green())
      .arg(color.blue())
      .arg(alpha);
}

// Settings item text (check boxes, labels, edits, combo boxes, buttons)
// inherits the dialog's font. The old fixed 9 pt default was too small to read
// comfortably, so the body text is set one step larger; page titles and the
// sidebar keep their original sizes (see settings.qss).
constexpr qreal kSettingsBodyPoint = 11.0;
} // namespace

ConfigWindow::ConfigWindow(QWidget* parent)
  : QWidget(parent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowIcon(QIcon(GlobalValues::iconPath()));
    setWindowTitle(tr("Configuration"));
    setObjectName(QStringLiteral("settingsRoot"));
    resize(1000, 680);
    setMinimumSize(800, 520);

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(12, 12, 0, 12);
    root->setSpacing(0);
    root->addWidget(buildSidebar());

    m_stack = new QStackedWidget(this);
    root->addWidget(m_stack, 1);

    m_generalConfig = new GeneralConf();
    addPage(tr("General"),
            QStringLiteral("config.svg"),
            m_generalConfig);

    m_visuals = new VisualsEditor();
    addPage(tr("Customise interface"), QStringLiteral("graphics.svg"),
            m_visuals);

    m_filenameEditor = new FileNameEditor();
    addPage(tr("Filename"), QStringLiteral("name_edition.svg"),
            m_filenameEditor);

    m_shortcuts = new ShortcutsWidget();
    addPage(tr("Shortcuts"), QStringLiteral("shortcut.svg"), m_shortcuts);

    m_aiConfig = new AiConfigWidget();
    addPage(tr("AI"), QStringLiteral("auto-awesome.svg"), m_aiConfig);

    m_translateConfig = new TranslateConfigWidget();
    addPage(tr("翻译"), QStringLiteral("translate.svg"), m_translateConfig);

    connect(this,
            &ConfigWindow::updateChildren,
            m_filenameEditor,
            &FileNameEditor::updateComponents);
    connect(this,
            &ConfigWindow::updateChildren,
            m_visuals,
            &VisualsEditor::updateComponents);
    connect(this,
            &ConfigWindow::updateChildren,
            m_generalConfig,
            &GeneralConf::updateComponents);
    connect(this,
            &ConfigWindow::updateChildren,
            m_aiConfig,
            &AiConfigWidget::updateComponents);
    connect(this,
            &ConfigWindow::updateChildren,
            m_translateConfig,
            &TranslateConfigWidget::updateComponents);
    connect(ConfigHandler::getInstance(),
            &ConfigHandler::fileChanged,
            this,
            &ConfigWindow::updateChildren);

    connect(m_stack,
            &QStackedWidget::currentChanged,
            this,
            [this](int index) {
                if (index >= 0 && index < m_navButtons.size()) {
                    m_navButtons.at(index)->setChecked(true);
                }
            });

    // Picking a preset recolours the toolbar *and* this dialog, live.
    connect(m_visuals->colorEditor(),
            &UIcolorEditor::colorsChanged,
            &UiTheme::instance(),
            &UiTheme::reload);
    connect(&UiTheme::instance(), &UiTheme::changed,
            this,
            &ConfigWindow::applyTheme);

    applyTheme();

    if (!m_navButtons.isEmpty()) {
        m_navButtons.first()->setChecked(true);
    }
    m_stack->setCurrentIndex(0);
}

void ConfigWindow::showPage(Page page)
{
    const int index = static_cast<int>(page);
    if (m_stack == nullptr || index < 0 || index >= m_stack->count()) {
        return;
    }
    m_stack->setCurrentIndex(index);
    if (index < m_navButtons.size()) {
        m_navButtons.at(index)->setChecked(true);
    }
}

QWidget* ConfigWindow::buildSidebar()
{
    auto* side = new QWidget(this);
    side->setObjectName(QStringLiteral("settingsSidebar"));
    side->setFixedWidth(kSidebarWidth);

    auto* layout = new QVBoxLayout(side);
    layout->setContentsMargins(10, 16, 10, 14);
    layout->setSpacing(2);

    auto* brand = new QWidget(side);
    auto* brandLayout = new QHBoxLayout(brand);
    brandLayout->setContentsMargins(8, 2, 8, 16);
    brandLayout->setSpacing(9);

    auto* mark = new QLabel(brand);
    mark->setPixmap(QPixmap(QStringLiteral(":/img/app/flameshot.png"))
                      .scaled(26,
                              26,
                              Qt::KeepAspectRatio,
                              Qt::SmoothTransformation));
    mark->setFixedSize(26, 26);
    brandLayout->addWidget(mark);

    auto* textColumn = new QVBoxLayout();
    textColumn->setSpacing(0);
    auto* name = new QLabel(QStringLiteral("AIShot"), brand);
    name->setObjectName(QStringLiteral("settingsBrand"));
    textColumn->addWidget(name);
    brandLayout->addLayout(textColumn);
    brandLayout->addStretch();
    layout->addWidget(brand);

    m_navGroup = new QButtonGroup(this);
    m_navGroup->setExclusive(true);
    auto* indicator = new SelectionPill(side, SelectionPill::Role::Navigation);
    indicator->track(m_navGroup);
    m_navLayout = new QVBoxLayout();
    m_navLayout->setContentsMargins(0, 0, 0, 0);
    m_navLayout->setSpacing(5);
    layout->addLayout(m_navLayout);
    layout->addStretch();

    return side;
}

int ConfigWindow::addPage(const QString& title,
                          const QString& iconName,
                          QWidget* content)
{
    auto* page = new QWidget(m_stack);
    auto* pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(26, 8, 18, 4);
    pageLayout->setSpacing(2);

    auto* titleLabel = new QLabel(title, page);
    titleLabel->setObjectName(QStringLiteral("pageTitle"));
    pageLayout->addWidget(titleLabel);
    pageLayout->addSpacing(13);

    auto* scroll = new QScrollArea(page);
    scroll->setObjectName(QStringLiteral("pageScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    auto* holder = new QWidget(scroll);
    auto* holderLayout = new QVBoxLayout(holder);
    holderLayout->setContentsMargins(0, 0, 8, 0);
    holderLayout->setSpacing(0);
    content->setParent(holder);
    holderLayout->addWidget(content);
    holderLayout->addStretch();
    scroll->setWidget(holder);
    pageLayout->addWidget(scroll, 1);

    const int index = m_stack->addWidget(page);

    initErrorIndicator(page, pageLayout, content);

    auto* button = new QToolButton(page);
    button->setText(title);
    button->setCheckable(true);
    button->setAutoRaise(true);
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setIconSize(QSize(34, 26));
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    button->setCursor(Qt::PointingHandCursor);
    m_navGroup->addButton(button, index);
    m_navLayout->addWidget(button);
    m_navButtons.append(button);
    m_navIcons.append(iconName);

    connect(button, &QToolButton::clicked, this, [this, index]() {
        m_stack->setCurrentIndex(index);
    });

    return index;
}

void ConfigWindow::initErrorIndicator(QWidget* page,
                                      QBoxLayout* pageLayout,
                                      QWidget* content)
{
    auto* label = new QLabel(page);
    label->setText(tr("<b>The configuration file has errors. Resolve them "
                      "before continuing.</b>"));
    label->setWordWrap(true);

    auto* resolve = new QPushButton(tr("Resolve"), page);
    resolve->setProperty("primary", true);
    resolve->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    connect(resolve, &QPushButton::clicked, this, [this]() {
        ConfigResolver().exec();
    });

    auto* row = new QWidget(page);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->addWidget(label, 1);
    rowLayout->addWidget(resolve, 0, Qt::AlignTop);
    row->setVisible(ConfigHandler().hasError());
    pageLayout->addWidget(row);

    content->setEnabled(!ConfigHandler().hasError());

    connect(ConfigHandler::getInstance(),
            &ConfigHandler::error,
            content,
            [content, row]() {
                content->setEnabled(false);
                row->show();
            });
    connect(ConfigHandler::getInstance(),
            &ConfigHandler::errorResolved,
            content,
            [content, row]() {
                content->setEnabled(true);
                row->hide();
            });
}

void ConfigWindow::applyTheme()
{
    const auto& theme = UiTheme::instance();
    QFont baseFont = font();
    baseFont.setPointSizeF(kSettingsBodyPoint);
    setFont(baseFont);

    QFile file(QStringLiteral(":/settings.qss"));
    if (file.open(QIODevice::ReadOnly)) {
        const auto navInk = theme.text;
        QString sheet = QString::fromUtf8(file.readAll());
        sheet.replace("%MAIN%", theme.main.name());
        sheet.replace("%SIDEBAR%", UiTheme::blend(theme.panel, theme.contrast, .045).name());
        sheet.replace("%TINT%", UiTheme::blend(theme.panel, theme.main, .085).name());
        sheet.replace("%ACCENT%", theme.accent.name());
        sheet.replace("%ON_MAIN%", theme.onMain.name());
        sheet.replace("%ON_CONTRAST%", navInk.name());
        sheet.replace("%ON_ACCENT%", theme.onAccent.name());
        sheet.replace("%NAV_TEXT%", translucent(navInk, 230));
        sheet.replace("%NAV_HOVER%", translucent(navInk, 24));
        sheet.replace("%GLYPH%", theme.dark ? "white" : "black");
        sheet.replace("%CANVAS%", theme.canvas.name());
        sheet.replace("%PANEL%", theme.panel.name());
        sheet.replace("%INK%", theme.text.name());
        sheet.replace("%MUTED%", theme.muted.name());
        sheet.replace("%BORDER%", theme.border.name());
        sheet.replace("%HOVER%", theme.hover.name());
        setStyleSheet(sheet);
    }

    // Keep the app-specific mark. Colour only the small category tiles.
    const QColor colors[] = { QColor("#86868B"), QColor("#007AFF"),
                              QColor("#FF9500"), QColor("#5856D6"),
                              QColor("#AF52DE"), QColor("#00A499") };
    for (int i = 0; i < m_navButtons.size() && i < m_navIcons.size(); ++i) {
        QPixmap tile(68, 52);
        tile.setDevicePixelRatio(2);
        tile.fill(Qt::transparent);
        QPainter p(&tile);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        const QColor base = colors[i % std::size(colors)];
        QLinearGradient color(0, 0, 0, 26);
        color.setColorAt(0, base.lighter(118));
        color.setColorAt(1, base);
        p.setBrush(color);
        p.drawRoundedRect(QRectF(0, 0, 26, 26), 7, 7);
        QIcon(PathInfo::whiteIconPath() + m_navIcons.at(i)).paint(&p, QRect(4, 4, 18, 18));
        p.end();
        m_navButtons.at(i)->setIcon(QIcon(tile));
    }
}

void ConfigWindow::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        close();
        return;
    }
    QWidget::keyPressEvent(event);
}
