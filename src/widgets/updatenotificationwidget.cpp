//
// Created by yuriypuchkov on 09.12.2020.
//

#include "updatenotificationwidget.h"
#include "utils/uitheme.h"
#include "utils/confighandler.h"

#include <QDesktopServices>
#include <QLabel>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <utility>

UpdateNotificationWidget::UpdateNotificationWidget(
  QWidget* parent,
  const QString& appLatestVersion,
  QString appLatestUrl)
  : QWidget(parent)
  , m_appLatestVersion(appLatestVersion)
  , m_appLatestUrl(std::move(appLatestUrl))
  , m_layout(nullptr)
{
    setMinimumSize(400, 100);
    initInternalPanel();
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setCursor(Qt::ArrowCursor);

    m_showAnimation = new QPropertyAnimation(m_internalPanel, "geometry", this);
    m_showAnimation->setEasingCurve(QEasingCurve::OutCubic);
    m_showAnimation->setDuration(UiTheme::animationsEnabled() ? 210 : 0);

    m_hideAnimation = new QPropertyAnimation(m_internalPanel, "geometry", this);
    m_hideAnimation->setEasingCurve(QEasingCurve::InCubic);
    m_hideAnimation->setDuration(UiTheme::animationsEnabled() ? 135 : 0);

    connect(m_hideAnimation,
            &QPropertyAnimation::finished,
            m_internalPanel,
            &QWidget::hide);
    setAppLatestVersion(appLatestVersion);
}

void UpdateNotificationWidget::show()
{
    setAttribute(Qt::WA_TransparentForMouseEvents, false);
    m_showAnimation->setStartValue(QRect(0, -height(), width(), height()));
    m_showAnimation->setEndValue(QRect(0, 0, width(), height()));
    m_internalPanel->show();
    m_showAnimation->start();
    QWidget::show();
}

void UpdateNotificationWidget::hide()
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    m_hideAnimation->setStartValue(QRect(0, 0, width(), height()));
    m_hideAnimation->setEndValue(QRect(0, -height(), 0, height()));
    m_hideAnimation->start();
    m_internalPanel->hide();
    QWidget::hide();
}

void UpdateNotificationWidget::setAppLatestVersion(const QString& latestVersion)
{
    m_appLatestVersion = latestVersion;
    QString newVersion =
      tr("New AIShot version %1 is available").arg(latestVersion);
    m_notification->setText(newVersion);
}

void UpdateNotificationWidget::laterButton()
{
    hide();
}

void UpdateNotificationWidget::ignoreButton()
{
    ConfigHandler().setIgnoreUpdateToVersion(m_appLatestVersion);
    hide();
}

void UpdateNotificationWidget::updateButton()
{
    // Store URL before closing widgets
    QString url = m_appLatestUrl;

    hide();
    if (parentWidget()) {
        parentWidget()->close();
    }

    // Open URL after closing widgets
    QDesktopServices::openUrl(QUrl(url));
}

void UpdateNotificationWidget::initInternalPanel()
{
    m_internalPanel = new QScrollArea(this);
    m_internalPanel->setAttribute(Qt::WA_NoMousePropagation);
    auto* widget = new QWidget();
    m_internalPanel->setWidget(widget);
    m_internalPanel->setWidgetResizable(true);

    UiTheme::instance().bindStyle(m_internalPanel, QStringLiteral(
      "QScrollArea{background:palette(window);border:1px solid palette(mid);"
      "border-radius:18px;}"
      "QPushButton{background:palette(base);border:none;padding:7px 12px;border-radius:14px;}"
      "QPushButton:hover{background:%TINT%;}"));
    m_internalPanel->hide();

    //
    m_layout = new QVBoxLayout();
    widget->setLayout(m_layout);

    // caption
    m_notification = new QLabel(m_appLatestVersion, this);
    m_layout->addWidget(m_notification);

    // buttons layout
    auto* buttonsLayout = new QHBoxLayout();
    auto* bottonsSpacer = new QSpacerItem(1, 1, QSizePolicy::Expanding);
    buttonsLayout->addSpacerItem(bottonsSpacer);
    m_layout->addLayout(buttonsLayout);

    // ignore
    auto* ignoreBtn = new QPushButton(tr("Ignore"), this);
    buttonsLayout->addWidget(ignoreBtn);
    connect(ignoreBtn,
            &QPushButton::clicked,
            this,
            &UpdateNotificationWidget::ignoreButton);

    // later
    auto* laterBtn = new QPushButton(tr("Later"), this);
    buttonsLayout->addWidget(laterBtn);
    connect(laterBtn,
            &QPushButton::clicked,
            this,
            &UpdateNotificationWidget::laterButton);

    // update
    auto* updateBtn = new QPushButton(tr("Update"), this);
    buttonsLayout->addWidget(updateBtn);
    connect(updateBtn,
            &QPushButton::clicked,
            this,
            &UpdateNotificationWidget::updateButton);
}
