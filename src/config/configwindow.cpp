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
#include "utils/colorutils.h"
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
constexpr int kSidebarWidth = 218;

QString foregroundFor(const QColor& background)
{
    return ColorUtils::colorIsDark(background) ? QStringLiteral("#ffffff")
                                               : QStringLiteral("#14161a");
}

QString translucent(const QColor& color, int alpha)
{
    return QStringLiteral("rgba(%1, %2, %3, %4)")
      .arg(color.red())
      .arg(color.green())
      .arg(color.blue())
      .arg(alpha);
}

QColor inkFor(const QColor& background)
{
    return ColorUtils::colorIsDark(background) ? QColor(255, 255, 255)
                                               : QColor(20, 22, 26);
}

// Base point size for the settings window body text. "standard" is already
// larger than the old fixed 9 pt system default; "large" (the default) is
// slightly bigger still so the dialog reads comfortably on a 1080p screen.
qreal settingsBasePoint(const QString& choice)
{
    if (choice == QStringLiteral("standard")) {
        return 10.0;
    }
    if (choice == QStringLiteral("xlarge")) {
        return 13.0;
    }
    if (choice == QStringLiteral("xxlarge")) {
        return 14.5;
    }
    return 11.5; // "large" / anything unrecognised
}
} // namespace

ConfigWindow::ConfigWindow(QWidget* parent)
  : QWidget(parent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowIcon(QIcon(GlobalValues::iconPath()));
    setWindowTitle(tr("Configuration"));
    setObjectName(QStringLiteral("settingsRoot"));
    resize(1000, 680);
    setMinimumSize(860, 560);

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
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
    addPage(tr("翻译"), QStringLiteral("graphics.svg"), m_translateConfig);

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
            this,
            &ConfigWindow::applyTheme);
    connect(m_visuals,
            &VisualsEditor::settingsFontChanged,
            this,
            &ConfigWindow::applyTheme);

    applyTheme();

    if (!m_navButtons.isEmpty()) {
        m_navButtons.first()->setChecked(true);
    }
    m_stack->setCurrentIndex(0);
}

QWidget* ConfigWindow::buildSidebar()
{
    auto* side = new QWidget(this);
    side->setObjectName(QStringLiteral("settingsSidebar"));
    side->setFixedWidth(kSidebarWidth);

    auto* layout = new QVBoxLayout(side);
    layout->setContentsMargins(10, 14, 10, 12);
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
    m_navLayout = new QVBoxLayout();
    m_navLayout->setContentsMargins(0, 0, 0, 0);
    m_navLayout->setSpacing(2);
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
    pageLayout->setContentsMargins(26, 22, 22, 14);
    pageLayout->setSpacing(2);

    auto* titleLabel = new QLabel(title, page);
    titleLabel->setObjectName(QStringLiteral("pageTitle"));
    pageLayout->addWidget(titleLabel);
    pageLayout->addSpacing(8);

    auto* scroll = new QScrollArea(page);
    scroll->setObjectName(QStringLiteral("pageScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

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
    button->setIconSize(QSize(16, 16));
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
    ConfigHandler config;
    const QColor main = config.uiColor();
    const QColor contrast = config.contrastUiColor();
    const QColor accent =
      ColorUtils::colorIsDark(main) || main.lightness() < 205 ? main : contrast;

    const qreal base = settingsBasePoint(config.settingsFontSize());
    QFont baseFont = font();
    baseFont.setPointSizeF(base);
    setFont(baseFont);

    QFile file(QStringLiteral(":/settings.qss"));
    if (file.open(QIODevice::ReadOnly)) {
        const QColor navInk = inkFor(contrast);
        QString sheet = QString::fromUtf8(file.readAll());
        sheet.replace(QStringLiteral("%MAIN%"), main.name());
        sheet.replace(QStringLiteral("%CONTRAST%"), contrast.name());
        sheet.replace(QStringLiteral("%ACCENT%"), accent.name());
        sheet.replace(QStringLiteral("%ON_MAIN%"), foregroundFor(main));
        sheet.replace(QStringLiteral("%ON_CONTRAST%"), foregroundFor(contrast));
        sheet.replace(QStringLiteral("%ON_ACCENT%"), foregroundFor(accent));
        sheet.replace(QStringLiteral("%NAV_TEXT%"), translucent(navInk, 196));
        sheet.replace(QStringLiteral("%NAV_SUB%"), translucent(navInk, 140));
        sheet.replace(QStringLiteral("%NAV_HOVER%"), translucent(navInk, 22));
        sheet.replace(QStringLiteral("%NAV_FONT%"), QString::number(base + 1.0, 'f', 1));
        sheet.replace(QStringLiteral("%BRAND_FONT%"), QString::number(base + 2.0, 'f', 1));
        sheet.replace(QStringLiteral("%TITLE_FONT%"), QString::number(base + 7.0, 'f', 1));
        sheet.replace(QStringLiteral("%GROUP_FONT%"), QString::number(base + 0.5, 'f', 1));
        setStyleSheet(sheet);
    }

    const QString prefix = ColorUtils::colorIsDark(contrast)
                             ? PathInfo::whiteIconPath()
                             : PathInfo::blackIconPath();
    for (int i = 0; i < m_navButtons.size() && i < m_navIcons.size(); ++i) {
        m_navButtons.at(i)->setIcon(QIcon(prefix + m_navIcons.at(i)));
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
