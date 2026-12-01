// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2018 Alejandro Sirgo Rica & Contributors

#include "capturelauncher.h"
#include "./ui_capturelauncher.h"
#include "config/cacheutils.h"
#include "core/flameshot.h"
#include "core/qguiappcurrentscreen.h"
#include "utils/colorutils.h"
#include "utils/confighandler.h"
#include "utils/globalvalues.h"
#include "utils/screenshotsaver.h"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QPixmap>
#include <QScreen>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
// The launcher follows the settings window: white card, rounded fields, chips
// for the common delays and one filled primary button.
QString launcherStyleSheet()
{
    ConfigHandler config;
    const QColor main = config.uiColor();
    const QColor contrast = config.contrastUiColor();
    const QColor accent = (ColorUtils::colorIsDark(main) || main.lightness() < 205)
                            ? main
                            : contrast;
    const QString onAccent =
      ColorUtils::colorIsDark(accent) ? QStringLiteral("#ffffff")
                                      : QStringLiteral("#14161a");
    const QString onMain =
      ColorUtils::colorIsDark(main) ? QStringLiteral("#ffffff")
                                    : QStringLiteral("#1d2129");

    QString sheet = QStringLiteral(R"(
QDialog { background: #ffffff; }
QLabel[role="title"] { font-size: 13pt; font-weight: 600; color: #16181d; }
QLabel[role="sub"] { color: #8b929c; font-size: 9pt; }
QLabel[role="section"] { color: #8b929c; font-size: 9pt; }
QComboBox, QSpinBox, QLineEdit {
    background: #ffffff;
    border: 1px solid #e3e5ea;
    border-radius: 6px;
    padding: 4px 8px;
    min-height: 20px;
    color: #1d2129;
    selection-background-color: %MAIN%;
}
QComboBox:focus, QSpinBox:focus, QLineEdit:focus { border-color: %ACCENT%; }
QComboBox::drop-down { border: 0; width: 18px; }
QSpinBox::up-button, QSpinBox::down-button { width: 0; border: 0; }
QToolButton[chip="true"] {
    background: #ffffff;
    border: 1px solid #e3e5ea;
    border-radius: 13px;
    padding: 3px 12px;
    color: #4b525c;
}
QToolButton[chip="true"]:hover { border-color: #c9ced7; }
QToolButton[chip="true"]:checked {
    background: %MAIN%;
    border-color: %MAIN%;
    color: %ON_MAIN%;
    font-weight: 600;
}
QPushButton#launchButton {
    background: %ACCENT%;
    color: %ON_ACCENT%;
    border: 0;
    border-radius: 8px;
    padding: 9px 26px;
    font-weight: 600;
}
QPushButton#launchButton:hover { background: %ACCENT_HOVER%; }
QPushButton#launchButton:disabled { background: #e6e8ee; color: #9aa1ab; }
QLabel#countdownLabel { color: %ACCENT%; font-size: 26px; font-weight: 700; }
)");
    sheet.replace(QStringLiteral("%MAIN%"), main.name());
    sheet.replace(QStringLiteral("%ON_MAIN%"), onMain);
    sheet.replace(QStringLiteral("%ACCENT%"), accent.name());
    sheet.replace(QStringLiteral("%ACCENT_HOVER%"), accent.lighter(112).name());
    sheet.replace(QStringLiteral("%ON_ACCENT%"), onAccent);
    return sheet;
}

// Small caps caption used for the row labels ("Area", "Delay", ...).
QLabel* sectionLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setProperty("role", "section");
    return label;
}
} // namespace

// https://github.com/KDE/spectacle/blob/941c1a517be82bed25d1254ebd735c29b0d2951c/src/Gui/KSWidget.cpp
// https://github.com/KDE/spectacle/blob/941c1a517be82bed25d1254ebd735c29b0d2951c/src/Gui/KSMainWindow.cpp

CaptureLauncher::CaptureLauncher(QDialog* parent)
  : QDialog(parent)
  , ui(new Ui::CaptureLauncher)
  , m_countdownTimer(new QTimer(this))
  , m_remainingSeconds(0)
{
    qApp->installEventFilter(this); // see eventFilter()
    ui->setupUi(this);
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowIcon(QIcon(GlobalValues::iconPath()));
    bool ok;

    ui->captureType->insertItem(
      1, tr("Rectangular Region"), CaptureRequest::GRAPHICAL_MODE);

#if defined(Q_OS_MACOS)
    // Following to MacOS philosophy (one application cannot be displayed on
    // more than one display)
    ui->captureType->insertItem(
      2, tr("Full Screen (Current Display)"), CaptureRequest::FULLSCREEN_MODE);
#else
    ui->captureType->insertItem(
      2, tr("Full Screen"), CaptureRequest::FULLSCREEN_MODE);
#endif

    // AIShot: there is no monitor to pick any more. A screenshot always covers
    // every monitor in one overlay, so the combo box is gone for good.
    ui->monitorLabel->setVisible(false);
    ui->monitorSelection->setVisible(false);

    // Chips spell out the presets; the spin box always shows the raw value so
    // the two never repeat the same words.
    ui->delayTime->setSpecialValueText(QString());
    ui->launchButton->setFocus();

    ui->countdownLabel->setVisible(false);
    ui->countdownLabel->setAlignment(Qt::AlignCenter);

    // Connect countdown timer
    connect(m_countdownTimer,
            &QTimer::timeout,
            this,
            &CaptureLauncher::updateCountdown);

    // Function to add or remove plural to seconds
    connect(ui->delayTime,
            static_cast<void (QSpinBox::*)(int)>(&QSpinBox::valueChanged),
            this,
            [this](int val) {
                // "No delay" is spelled out via specialValueText, so it must
                // not carry a suffix as well.
                QString suffix;
                if (val == 1) {
                    suffix = tr(" second");
                } else if (val > 1) {
                    suffix = tr(" seconds");
                }
                this->ui->delayTime->setSuffix(suffix);
                updateDelayChips(val);
            });

    connect(ui->launchButton,
            &QPushButton::clicked,
            this,
            &CaptureLauncher::startCapture);

    connect(ui->captureType,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            [this]() {
                auto mode = static_cast<CaptureRequest::CaptureMode>(
                  ui->captureType->currentData().toInt());
                if (mode == CaptureRequest::CaptureMode::GRAPHICAL_MODE) {
                    ui->sizeLabel->show();
                    ui->screenshotX->show();
                    ui->screenshotY->show();
                    ui->screenshotWidth->show();
                    ui->screenshotHeight->show();
                } else {
                    ui->sizeLabel->hide();
                    ui->screenshotX->hide();
                    ui->screenshotY->hide();
                    ui->screenshotWidth->hide();
                    ui->screenshotHeight->hide();
                }
            });

    loadLastRegion();
    // Keep the region inputs in sync with the last accepted selection, also
    // for captures started outside the launcher (tray icon, `flameshot gui`)
    connect(Flameshot::instance(),
            &Flameshot::captureTaken,
            this,
            &CaptureLauncher::loadLastRegion);

    ui->screenshotWidth->setMaximumWidth(70);
    ui->screenshotHeight->setMaximumWidth(70);
    ui->screenshotX->setMaximumWidth(70);
    ui->screenshotY->setMaximumWidth(70);
    // --- look ------------------------------------------------------------
    ui->horizontalLayout_4->setContentsMargins(18, 16, 18, 16);
    ui->verticalLayout_2->setSpacing(10);
    ui->modeLabel->setVisible(false);
    ui->areaLabel->setText(tr("Mode"));
    ui->areaLabel->setProperty("role", "section");
    ui->delayLabel->setProperty("role", "section");
    ui->sizeLabel->setProperty("role", "section");
    ui->modeLabel->setToolTip(tr("What is captured."));
    ui->sizeLabel->setToolTip(tr("Width, height and the X/Y offset of the "
                                 "selection."));
    ui->screenshotWidth->setToolTip(tr("Width"));
    ui->screenshotHeight->setToolTip(tr("Height"));
    ui->screenshotX->setToolTip(tr("X offset"));
    ui->screenshotY->setToolTip(tr("Y offset"));

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 2);
    headerLayout->setSpacing(10);
    auto* logo = new QLabel(header);
    logo->setPixmap(QPixmap(QStringLiteral(":img/app/flameshot.png"))
                      .scaled(30,
                              30,
                              Qt::KeepAspectRatio,
                              Qt::SmoothTransformation));
    logo->setFixedSize(30, 30);
    headerLayout->addWidget(logo);
    auto* titles = new QVBoxLayout();
    titles->setSpacing(0);
    auto* title = new QLabel(tr("Screenshot"), header);
    title->setProperty("role", "title");
    auto* subtitle = new QLabel(tr("Pick the area, then take the shot."), header);
    subtitle->setProperty("role", "sub");
    titles->addWidget(title);
    titles->addWidget(subtitle);
    headerLayout->addLayout(titles);
    headerLayout->addStretch();
    ui->verticalLayout_2->insertWidget(0, header);

    // Common delays as chips; the spin box next to them stays for anything
    // else.
    auto* delayBox = new QWidget(this);
    auto* delayLayout = new QHBoxLayout(delayBox);
    delayLayout->setContentsMargins(0, 0, 0, 0);
    delayLayout->setSpacing(6);
    for (const int seconds : { 0, 3, 5, 10 }) {
        auto* chip = new QToolButton(delayBox);
        chip->setProperty("chip", true);
        chip->setCheckable(true);
        chip->setAutoExclusive(true);
        chip->setCursor(Qt::PointingHandCursor);
        chip->setText(seconds == 0 ? tr("No delay") : tr("%1 s").arg(seconds));
        connect(chip, &QToolButton::clicked, this, [this, seconds]() {
            ui->delayTime->setValue(seconds);
        });
        delayLayout->addWidget(chip);
        m_delayChips.insert(seconds, chip);
    }
    ui->gridLayout_3->removeWidget(ui->delayTime);
    ui->delayTime->setFixedWidth(78);
    delayLayout->addWidget(ui->delayTime);
    delayLayout->addStretch();
    ui->gridLayout_3->addWidget(delayBox, 3, 1);
    updateDelayChips(ui->delayTime->value());

    setStyleSheet(launcherStyleSheet());

    adjustSize();
    show();
    // Call show() first, otherwise the correct geometry cannot be fetched
    // for centering the window on the screen
    QRect position = frameGeometry();
    QScreen* screen = QGuiAppCurrentScreen().currentScreen();
    position.moveCenter(screen->availableGeometry().center());
    move(position.topLeft());

}

// HACK:
// https://github.com/KDE/spectacle/blob/fa1e780b8bf3df3ac36c410b9ece4ace041f401b/src/Gui/KSMainWindow.cpp#L70
void CaptureLauncher::startCapture()
{
    ui->launchButton->setEnabled(false);

    const int delaySeconds = ui->delayTime->value();
    auto const additionalDelayToHideUI = 600;
    auto const secondsToMilliseconds = 1000;
    auto mode = static_cast<CaptureRequest::CaptureMode>(
      ui->captureType->currentData().toInt());
    const bool regionMode =
      mode == CaptureRequest::CaptureMode::GRAPHICAL_MODE;

    // Two flavours of "delayed capture":
    //  * full screen - wait the given seconds, then grab the desktop and save
    //    it, no editor in between;
    //  * region - enter the overlay right away so the user can draw, and let
    //    the overlay export the selection once the same time is up.
    if (regionMode) {
        // The launcher must not sit on top of the area being selected, so it
        // leaves at once; the countdown lives in the overlay's own timer.
        hide();
    } else if (delaySeconds > 0) {
        m_remainingSeconds = delaySeconds;
        ui->countdownLabel->setVisible(true);
        ui->countdownLabel->setText(QString::number(m_remainingSeconds));
        m_countdownTimer->start(1000);
    } else {
        hide();
    }

    CaptureRequest req(
      mode,
      regionMode
        ? additionalDelayToHideUI
        : additionalDelayToHideUI + delaySeconds * secondsToMilliseconds);
    if (regionMode && delaySeconds > 0) {
        req.setAutoAcceptAfter(delaySeconds * secondsToMilliseconds);
    }

    if (mode == CaptureRequest::CaptureMode::GRAPHICAL_MODE) {
        req.setInitialSelection(QRect(ui->screenshotX->text().toInt(),
                                      ui->screenshotY->text().toInt(),
                                      ui->screenshotWidth->text().toInt(),
                                      ui->screenshotHeight->text().toInt()));
    }

    // No monitor selection: the capture always spans every screen.
    req.setSelectedMonitor(-1);

    connectCaptureSlots();
    Flameshot::instance()->requestCapture(req);
}

void CaptureLauncher::loadLastRegion()
{
    auto lastRegion = getLastRegion();
    ui->screenshotX->setText(QString::number(lastRegion.x()));
    ui->screenshotY->setText(QString::number(lastRegion.y()));
    ui->screenshotWidth->setText(QString::number(lastRegion.width()));
    ui->screenshotHeight->setText(QString::number(lastRegion.height()));
}

void CaptureLauncher::connectCaptureSlots() const
{
    connect(Flameshot::instance(),
            &Flameshot::captureTaken,
            this,
            &CaptureLauncher::onCaptureTaken);
    connect(Flameshot::instance(),
            &Flameshot::captureFailed,
            this,
            &CaptureLauncher::onCaptureFailed);
}

void CaptureLauncher::disconnectCaptureSlots() const
{
    // Hack for MacOS
    // for some strange reasons MacOS sends multiple "captureTaken" signals
    // (random number, usually from 1 up to 20).
    // So now it enables signal on "Capture new screenshot" button and disables
    // on first success of fail.
    disconnect(Flameshot::instance(),
               &Flameshot::captureTaken,
               this,
               &CaptureLauncher::onCaptureTaken);
    disconnect(Flameshot::instance(),
               &Flameshot::captureFailed,
               this,
               &CaptureLauncher::onCaptureFailed);
}

void CaptureLauncher::onCaptureTaken(QPixmap const& screenshot)
{
    // MacOS specific, more details in the function disconnectCaptureSlots()
    disconnectCaptureSlots();
    m_countdownTimer->stop();
    ui->countdownLabel->setVisible(false);

    auto mode = static_cast<CaptureRequest::CaptureMode>(
      ui->captureType->currentData().toInt());

    if (mode == CaptureRequest::FULLSCREEN_MODE) {
        saveToFilesystemGUI(screenshot);
    }
    ui->launchButton->setEnabled(true);
}

void CaptureLauncher::onCaptureFailed()
{
    // MacOS specific, more details in the function disconnectCaptureSlots()
    disconnectCaptureSlots();
    m_countdownTimer->stop();
    ui->countdownLabel->setVisible(false);
    show();
    ui->launchButton->setEnabled(true);
}

void CaptureLauncher::updateDelayChips(int seconds)
{
    for (auto it = m_delayChips.cbegin(); it != m_delayChips.cend(); ++it) {
        it.value()->setChecked(it.key() == seconds);
    }
}

void CaptureLauncher::updateCountdown()
{
    m_remainingSeconds--;

    if (m_remainingSeconds > 0) {
        ui->countdownLabel->setText(QString::number(m_remainingSeconds));
    } else {
        m_countdownTimer->stop();
        ui->countdownLabel->setVisible(false);
        hide();
    }
}

CaptureLauncher::~CaptureLauncher()
{
    delete ui;
}
