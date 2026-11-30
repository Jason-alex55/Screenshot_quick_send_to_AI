// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include <QScrollArea>
#include <QWidget>

class QBoxLayout;

class QVBoxLayout;
class QCheckBox;
class QPushButton;
class QLabel;
class QLineEdit;
class QSpinBox;
class QComboBox;

class GeneralConf : public QWidget
{
    Q_OBJECT
public:
    explicit GeneralConf(QWidget* parent = nullptr);
    enum xywh_position
    {
        xywh_none = 0,
        xywh_top_left = 1,
        xywh_bottom_left = 2,
        xywh_top_right = 3,
        xywh_bottom_right = 4,
        xywh_center = 5
    };

public slots:
    void updateComponents();

private slots:
    void showHelpChanged(bool checked);
    void saveLastRegion(bool checked);
    void showSidePanelButtonChanged(bool checked);
    void showDesktopNotificationChanged(bool checked);
#if !defined(DISABLE_UPDATE_CHECKER)
    void checkForUpdatesChanged(bool checked);
#endif
    void hideAiOnCaptureChanged(bool checked);
    void autostartChanged(bool checked);
#if defined(Q_OS_WIN)
    void preloadAiWebChanged(bool checked);
#endif
    void ropeEnabledChanged(bool checked);
    void changeRopeSavePath();
    void historyConfirmationToDelete(bool checked);
    void uploadHistoryMaxChanged(int max);
    void saveAfterCopyChanged(bool checked);
    void changeSavePath();
    void importConfiguration();
    void exportFileConfiguration();
    void resetConfiguration();
    void togglePathFixed();
    void uploadClientKeyEdited();
    void useJpgForClipboardChanged(bool checked);
    void setSaveAsFileExtension(const QString& extension);
    void setGeometryLocation(int index);
    void setSelGeoHideTime(int v);
    void setJpegQuality(int v);
    void setReverseArrow(bool checked);
    void setInsecurePixelate(bool checked);
#if defined(Q_OS_MACOS)
    void useNativeFullscreenChanged(bool checked);
#endif
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    void useX11LegacyScreenshotChanged(bool checked);
#endif

private:
    QBoxLayout* m_sectionLayout = nullptr;

    void beginSection(const QString& title);
    void addRow(QWidget* widget);
    void addRow(QLayout* layout);

    const QString chooseFolder(const QString& currentPath = "");
    // Folder shown next to the rope switch, with the Pictures/AIShot default
    // filled in so the user never sees an empty box.
    QString ropeFolder() const;

    void initHideAiOnCapture();
    void initAntialiasingPinZoom();
    void initAutostart();
#if defined(Q_OS_WIN)
    void initPreloadAiWeb();
#endif
    void initRope();
#if !defined(DISABLE_UPDATE_CHECKER)
    void initCheckForUpdates();
#endif
    void initConfigButtons();
    void initCopyAndCloseAfterUpload();
    void initCopyOnDoubleClick();
    void initCopyPathAfterSave();
    void initHistoryConfirmationToDelete();
    void initPredefinedColorPaletteLarge();
    void initSaveAfterCopy();
    void initScrollArea();
    void initShowDesktopNotification();
    void initShowAbortNotification();
    void initShowHelp();
    void initShowMagnifier();
    void initShowQuitPrompt();
    void initShowSidePanelButton();
    void initShowStartupLaunchMessage();
    void initShowTrayIcon();
    void initSquareMagnifier();
    void initUploadWithoutConfirmation();
    void initUseJpgForClipboard();
    void initUploadHistoryMax();
    void initUploadClientSecret();
    void initSaveLastRegion();
    void initShowSelectionGeometry();
    void initJpegQuality();
    void initReverseArrow();
    void initDrawCircleCounterOutline();
    void initInsecurePixelate();
#if defined(Q_OS_MACOS)
    void initUseNativeFullscreen();
#endif
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    void initUseX11LegacyScreenshot();
#endif

    void _updateComponents(bool allowEmptySavePath);

    // class members
    QVBoxLayout* m_layout;
    QVBoxLayout* m_scrollAreaLayout;
    QScrollArea* m_scrollArea;
    QCheckBox* m_sysNotifications;
    QCheckBox* m_showTray;
    QCheckBox* m_helpMessage;
    QCheckBox* m_sidePanelButton;
#if !defined(DISABLE_UPDATE_CHECKER)
    QCheckBox* m_checkForUpdates;
#endif
    QCheckBox* m_hideAiOnCapture;
    QCheckBox* m_autostart;
#if defined(Q_OS_WIN)
    QCheckBox* m_preloadAiWeb;
#endif
    QCheckBox* m_ropeEnabled;
    QLineEdit* m_ropeSavePath;
    QPushButton* m_changeRopePath;
    QCheckBox* m_showStartupLaunchMessage;
    QCheckBox* m_copyURLAfterUpload;
    QCheckBox* m_copyPathAfterSave;
    QCheckBox* m_antialiasingPinZoom;
    QCheckBox* m_saveLastRegion;
    QCheckBox* m_uploadWithoutConfirmation;
    QPushButton* m_importButton;
    QPushButton* m_exportButton;
    QPushButton* m_resetButton;
    QCheckBox* m_saveAfterCopy;
    QLineEdit* m_savePath;
    QLineEdit* m_uploadClientKey;
    QPushButton* m_changeSaveButton;
    QCheckBox* m_screenshotPathFixedCheck;
    QCheckBox* m_historyConfirmationToDelete;
    QCheckBox* m_useJpgForClipboard;
    QSpinBox* m_uploadHistoryMax;
    QComboBox* m_setSaveAsFileExtension;
    QCheckBox* m_predefinedColorPaletteLarge;
    QCheckBox* m_showMagnifier;
    QCheckBox* m_squareMagnifier;
    QCheckBox* m_copyOnDoubleClick;
    QCheckBox* m_showSelectionGeometry;
    QComboBox* m_selectGeometryLocation;
    QSpinBox* m_xywhTimeout;
    QSpinBox* m_jpegQuality;
    QCheckBox* m_reverseArrow;
    QCheckBox* m_drawCircleCounterOutline;
    QCheckBox* m_insecurePixelate;
#if defined(Q_OS_MACOS)
    QCheckBox* m_useNativeFullscreen;
#endif
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    QCheckBox* m_useX11LegacyScreenshot;
#endif
};
