// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "confighandler.h"
#include "tools/capturetool.h"
#include "utils/abstractlogger.h"
#include "utils/valuehandler.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QKeySequence>
#include <QMap>
#include <QSharedPointer>
#include <QStandardPaths>
#include <QVector>
#include <stdexcept>

#if defined(Q_OS_MACOS)
#include <QProcess>
#endif

// HELPER FUNCTIONS

bool verifyLaunchFile()
{
#if defined(Q_OS_UNIX)
    QString path = QStandardPaths::locate(QStandardPaths::GenericConfigLocation,
                                          "autostart/",
                                          QStandardPaths::LocateDirectory) +
                   "Flameshot.desktop";
    bool res = QFile(path).exists();
#elif defined(Q_OS_WIN)
    QSettings bootUpSettings(
      "HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run",
      QSettings::NativeFormat);
    const QString appPath =
      QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    const QString startupValue = bootUpSettings.value("AIShot").toString();
    bool res = startupValue ==
               QStringLiteral("\"%1\" --start-in-tray").arg(appPath);
#endif
    return res;
}

// VALUE HANDLING

/**
 * Use this to declare a setting with a type that is either unrecognized by
 * QVariant or if you need to place additional constraints on its value.
 * @param KEY Name of the setting as in the config file
 *            (a C-style string literal)
 * @param TYPE An instance of a `ValueHandler` derivative. This must be
 *             specified in the form of a constructor, or the macro will
 *             misbehave.
 */
#define OPTION(KEY, TYPE)                                                      \
    {                                                                          \
        QStringLiteral(KEY), QSharedPointer<ValueHandler>(new TYPE)            \
    }

#define SHORTCUT(NAME, DEFAULT_VALUE)                                          \
    {                                                                          \
        QStringLiteral(NAME), QSharedPointer<KeySequence>(new KeySequence(     \
                                QKeySequence(QLatin1String(DEFAULT_VALUE))))   \
    }

/**
 * This map contains all the information that is needed to parse, verify and
 * preprocess each configuration option in the General section.
 * NOTE: Please keep it well structured
 */
// clang-format off
static QMap<class QString, QSharedPointer<ValueHandler>>
        recognizedGeneralOptions = {
//         KEY                            TYPE                 DEFAULT_VALUE
    OPTION("showHelp"                    ,Bool               ( true          )),
    OPTION("showSidePanelButton"         ,Bool               ( true          )),
    OPTION("showDesktopNotification"     ,Bool               ( true          )),
    OPTION("showAbortNotification"       ,Bool               ( true          )),
    OPTION("disabledTrayIcon"            ,Bool               ( false         )),
    OPTION("historyConfirmationToDelete" ,Bool               ( true          )),
#if !defined(DISABLE_UPDATE_CHECKER)
    OPTION("checkForUpdates"             ,Bool               ( true          )),
#endif
    OPTION("allowMultipleGuiInstances"   ,Bool               ( false         )),
    // Off by default: the AI window stays on screen and can be photographed
    // with everything else. Turning it on restores the clean shot (the window
    // is parked off-desktop, exactly like every build before 2026-11-15).
    OPTION("hideAiOnCapture"             ,Bool               ( false         )),
    OPTION("showMagnifier"               ,Bool               ( false         )),
    OPTION("squareMagnifier"             ,Bool               ( false         )),
    OPTION("autoCloseIdleDaemon"         ,Bool               ( false         )),
    OPTION("startupLaunch"               ,Bool               ( false         )),
    OPTION("takeoverAltA"                ,Bool               ( true          )),
    // Keep the AI web pages loaded from startup so "AI search" opens instantly.
    // Off means the first search per session pays for the WebView2 cold start.
    OPTION("preloadAiWeb"                ,Bool               ( true          )),
    // Send the screenshot to the page as soon as it has been attached, instead
    // of leaving it in the composer for the user to press Send.
    OPTION("autoSendAiScreenshot"        ,Bool               ( false         )),
    // Text typed into the provider's chat box together with the screenshot.
    // Usually a question ("what does this error mean"). Empty is the default.
    OPTION("aiScreenshotPrompt"          ,String             (""             )),
    OPTION("aiQuickInput"                ,Bool               ( true          )),
    // Empty string means factory defaults. [] means all commands were removed.
    OPTION("aiQuickCommands"             ,String             (""             )),
    // User-added AI websites (JSON array, written by the AI settings page).
    // New-user standard: KIMI is pre-added as a custom AI website (no API key).
    OPTION("customAiProviders"           ,String             ("[{\"id\":\"custom-c6119c63be\",\"name\":\"KIMI\",\"url\":\"https://www.kimi.com/\"}]")),
    // Local OCR and in-place translation.
    // Open the translation result window right after a capture is accepted and
    // run OCR + translation without another click (off: the toolbar button and
    // the window's own button start it).
    OPTION("translateAutoAfterCapture"   ,Bool               ( false         )),
    // Load the OCR models when the application starts (about half a second and
    // ~50 MB) instead of on the first capture.
    OPTION("translatePreloadOcr"         ,Bool               ( false         )),
    // Load the translation model for translateTargetDirection at startup (~250 MB).
    // The spec's "no loading on click" latency needs this on.
    OPTION("translatePreloadModels"      ,Bool               ( false         )),
    // "auto" or one of zh-en / en-zh / zh-ja / ja-zh.
    OPTION("translateTargetDirection"    ,String             ("auto"         )),
    // Keep the translate button on the capture toolbar (the button list in
    // 设置 → 常规 can also add or remove it individually).
    OPTION("translateShowButton"         ,Bool               ( true          )),
    // Empty = <AppDataLocation>/models. Model files are updated independently
    // of the application, so the folder is configurable and not compiled in.
    OPTION("translateModelsDir"          ,String             (QString()      )),
    // Downloadable component repository (manifest.json lives under this base
    // URL). Hosted on ModelScope (魔搭社区): aishot-models, master branch.
    // AISHOT_TRANSLATE_PACKAGES_URL still overrides it; an explicit empty
    // value in the ini disables the download list with a clear message.
    OPTION("translatePackagesUrl"        ,String             ("https://www.modelscope.cn/models/Jasonazur/aishot-models/resolve/master/" )),
    // Translation engine: "local" (offline models) or "deepseek" (DeepSeek
    // chat completion API; any failure falls back to the local models).
    OPTION("translateBackend"            ,String             ("local"        )),
    // DeepSeek API credentials. The key is stored in the local ini file in
    // plain text (like every other option here); empty means "not configured".
    OPTION("translateDeepSeekApiKey"     ,String             (QString()      )),
    OPTION("translateDeepSeekBaseUrl"    ,String             ("https://api.deepseek.com")),
    OPTION("translateDeepSeekModel"      ,String             ("deepseek-chat")),
    // Kill switch for the ICoreWebView2_19 memory target. Set to false in the
    // ini to make every page behave exactly as before that feature existed.
    OPTION("trimInactiveWebMemory"       ,Bool               ( true          )),
    OPTION("showStartupLaunchMessage"    ,Bool               ( true          )),
    OPTION("showQuitPrompt"              ,Bool               ( false         )),
    // First-run onboarding (written by the welcome wizard)
    OPTION("welcomeShown"                ,Bool               ( false         )),
    // ChatGPT is the default send target; the settings page and the AI
    // picker under a screenshot can still switch it.
    OPTION("defaultAiProvider"           ,String             ("chatgpt")),
    // AI shown in the question box under a screenshot. Empty follows
    // defaultAiProvider; picking one in that dropdown only remembers this
    // preference for the next screenshot and never reorders the AI window tabs.
    OPTION("quickAskAiProvider"          ,String             ("")),
    OPTION("copyURLAfterUpload"          ,Bool               ( true          )),
    OPTION("copyPathAfterSave"           ,Bool               ( false         )),
    OPTION("antialiasingPinZoom"         ,Bool               ( true          )),
    OPTION("useJpgForClipboard"          ,Bool               ( false         )),
#if defined(Q_OS_MACOS)
    OPTION("useNativeFullscreen"         ,Bool               ( false         )),
#endif
    OPTION("uploadWithoutConfirmation"   ,Bool               ( false         )),
    OPTION("saveAfterCopy"               ,Bool               ( false         )),
    OPTION("savePath"                    ,ExistingDir        (               )),
    OPTION("savePathFixed"               ,Bool               ( false         )),
    // Rope (图绳): a clothesline of screenshots along the top screen edge.
    // On by default (2026-11-15): the user asked for the feature to be part
    // of the product out of the box; Settings > General can still switch it off.
    OPTION("ropeEnabled"                 ,Bool               ( true          )),
    // Plain String, not ExistingDir: an unset folder has to stay empty so
    // RopeStore can fall back to <Pictures>/AIShot. ExistingDir would answer
    // with <Pictures> and silently drop the pictures one level too high.
    OPTION("ropeSavePath"                ,String             (QString()      )),
    OPTION("saveAsFileExtension"         ,SaveFileExtension  (               )),
    OPTION("saveLastRegion"              ,Bool               ( false         )),
    OPTION("uploadHistoryMax"            ,LowerBoundedInt    ( 0, 25         )),
    // Legacy key: the spin box was removed from the settings window on
    // 2026-11-17 and the limit is hard-coded to 100 in CaptureWidget. The entry
    // stays so old ini files that still carry "undoLimit" keep validating.
    OPTION("undoLimit"                   ,BoundedInt         ( 0, 999, 100   )),
    // Interface tab
    OPTION("uiLanguage"                  ,String             ( "zh_CN"       )),
    OPTION("uiTheme"                     ,String             ( "system"      )),
    // Accept the retired slider key in existing profiles without applying it.
    OPTION("glassTint"                   ,BoundedInt         ( 0, 100, 40    )),
    // Default palette: #D63B74 (rose, toolbar) + #1C1C1C (charcoal, glyphs /
    // active tool). This is the "rose + charcoal" preset the user settled on
    // on 2026-12-01.
    OPTION("uiColor"                     ,Color              ( {214, 59, 116} )),
    OPTION("contrastUiColor"             ,Color              ( {28, 28, 28}   )),
    OPTION("contrastOpacity"             ,BoundedInt         ( 0, 255, 188   )),
    OPTION("buttons"                     ,ButtonList         ( {}            )),
    OPTION("toolbarToolsMigrated"        ,Bool               ( false         )),
    // Filename Editor tab
    OPTION("filenamePattern"             ,FilenamePattern    ( {}            )),
    // Others
    // drawThickness shared by Pencil, Line, Arrow, Rectangular Selection, Circle
    OPTION("drawThickness"               ,LowerBoundedInt    ( 1, 23         )),
    OPTION("drawFontSize"                ,LowerBoundedInt    ( 1, 8          )),
    OPTION("drawCircleCounterSize"       ,LowerBoundedInt    ( 1, 1          )),
    OPTION("drawCircleCounterOutline"    ,Bool               ( true          )),
    OPTION("drawPixelateSize"            ,LowerBoundedInt    ( 1, 2          )),
    OPTION("drawRectangleSize"           ,LowerBoundedInt    ( 1, 1          )),
    OPTION("drawMarkerSize"              ,LowerBoundedInt    ( 1, 5          )),
    OPTION("drawColor"                   ,Color              ( {2, 162, 246} )),
    OPTION("userColors"                  ,UserColors         ( 3, 17         )),
    OPTION("ignoreUpdateToVersion"       ,String             ( ""            )),
    OPTION("keepOpenAppLauncher"         ,Bool               ( false         )),
    OPTION("fontFamily"                  ,String             ( ""            )),
    // PREDEFINED_COLOR_PALETTE_LARGE is defined in src/CMakeList.txt file and can be overwritten in GitHub actions
    OPTION("predefinedColorPaletteLarge", Bool               ( PREDEFINED_COLOR_PALETTE_LARGE )),
    // NOTE: If another tool size is added besides drawThickness and
    // drawFontSize, remember to update ConfigHandler::toolSize
    OPTION("copyOnDoubleClick"           ,Bool               ( false         )),
    OPTION("uploadClientSecret"          ,String             ( "313baf0c7b4d3ff" )),
    OPTION("showSelectionGeometry"       , BoundedInt        ( 0, 5, 4       )),
    OPTION("showSelectionGeometryHideTime", LowerBoundedInt  ( 0, 2998       )),
    OPTION("jpegQuality"                 , BoundedInt        ( 0,100,100     )),
    OPTION("reverseArrow"                ,Bool               ( false         )),
    OPTION("arrowStyle"                  ,BoundedInt         ( 0, 1, 0       )),
    OPTION("insecurePixelate"            ,Bool               ( false         )),
#if defined(Q_OS_WIN)
    // Not visible on settings dialog
    OPTION("ignorePrntScrForcesSnipping" ,Bool               ( true          )),
#endif
#if !defined(Q_OS_MACOS)
    // Auto-select the monitor under the cursor instead of showing
    // the monitor selection UI. Not supported on Wayland.
    OPTION("captureActiveMonitor"         ,Bool               ( false         )),
#endif
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    // Bypass freedesktop portal and use Qt's native X11
    // screenshot method. Intended for WMs without xdg-desktop-portal.
    OPTION("useX11LegacyScreenshot"      ,Bool               ( false         )),
#endif
};

static QMap<QString, QSharedPointer<KeySequence>> recognizedShortcuts = {
//           NAME                           DEFAULT_SHORTCUT
    SHORTCUT("TYPE_PENCIL"              ,   "P"                     ),
    SHORTCUT("TYPE_DRAWER"              ,   "D"                     ),
    SHORTCUT("TYPE_ARROW"               ,   "A"                     ),
    SHORTCUT("TYPE_SELECTION"           ,   "S"                     ),
    SHORTCUT("TYPE_RECTANGLE"           ,   "R"                     ),
    SHORTCUT("TYPE_CIRCLE"              ,   "C"                     ),
    SHORTCUT("TYPE_MARKER"              ,   "M"                     ),
    SHORTCUT("TYPE_MOVESELECTION"       ,   "Ctrl+M"                ),
    SHORTCUT("TYPE_UNDO"                ,   "Ctrl+Z"                ),
    SHORTCUT("TYPE_COPY"                ,   "Ctrl+C"                ),
    SHORTCUT("TYPE_SAVE"                ,   "Ctrl+S"                ),
    SHORTCUT("TYPE_ACCEPT"              ,   "Return"                ),
    SHORTCUT("TYPE_EXIT"                ,   "Ctrl+Q"                ),
    SHORTCUT("TYPE_CANCEL"              ,   "Ctrl+Backspace"        ),
#ifdef ENABLE_IMGUR
    SHORTCUT("TYPE_IMAGEUPLOADER"       ,                           ),
#endif
#if !defined(Q_OS_MACOS)
    SHORTCUT("TYPE_OPEN_APP"            ,   "Ctrl+O"                ),
#endif
    SHORTCUT("TYPE_PIXELATE"            ,   "B"                     ),
    SHORTCUT("TYPE_INVERT"              ,   "I"                     ),
    SHORTCUT("TYPE_REDO"                ,   "Ctrl+Shift+Z"          ),
    SHORTCUT("TYPE_TEXT"                ,   "T"                     ),
    SHORTCUT("TYPE_TOGGLE_PANEL"        ,   "Space"                 ),
    SHORTCUT("TYPE_GRAB_COLOR"          ,   "G"                     ),
    SHORTCUT("TYPE_RESIZE_LEFT"         ,   "Shift+Left"            ),
    SHORTCUT("TYPE_RESIZE_RIGHT"        ,   "Shift+Right"           ),
    SHORTCUT("TYPE_RESIZE_UP"           ,   "Shift+Up"              ),
    SHORTCUT("TYPE_RESIZE_DOWN"         ,   "Shift+Down"            ),
    SHORTCUT("TYPE_SYM_RESIZE_LEFT"     ,   "Ctrl+Shift+Left"       ),
    SHORTCUT("TYPE_SYM_RESIZE_RIGHT"    ,   "Ctrl+Shift+Right"      ),
    SHORTCUT("TYPE_SYM_RESIZE_UP"       ,   "Ctrl+Shift+Up"         ),
    SHORTCUT("TYPE_SYM_RESIZE_DOWN"     ,   "Ctrl+Shift+Down"       ),
    SHORTCUT("TYPE_SELECT_ALL"          ,   "Ctrl+A"                ),
    SHORTCUT("TYPE_MOVE_LEFT"           ,   "Left"                  ),
    SHORTCUT("TYPE_MOVE_RIGHT"          ,   "Right"                 ),
    SHORTCUT("TYPE_MOVE_UP"             ,   "Up"                    ),
    SHORTCUT("TYPE_MOVE_DOWN"           ,   "Down"                  ),
    SHORTCUT("TYPE_COMMIT_CURRENT_TOOL" ,   "Ctrl+Return"           ),
#if defined(Q_OS_WIN)
    // AIShot: Alt+S, not Alt+A. Alt+A belongs to WeChat on almost every
    // Windows box a new user has ever touched, and a capture tool that fights
    // WeChat for it loses. Alt+A is still available - it just has to be picked
    // on purpose, and then "take over Alt+A" decides whether we claim it.
    SHORTCUT("TAKE_SCREENSHOT"          ,   "Alt+S"                 ),
#endif
    // AIShot: global hotkey that brings the AI web chat window up without
    // taking a screenshot. Declared outside the platform blocks so the key is
    // recognised everywhere a config file may travel.
    SHORTCUT("OPEN_AI_CHAT"             ,   "Alt+D"                 ),
#if defined(Q_OS_MACOS)
    SHORTCUT("TYPE_DELETE_CURRENT_TOOL" ,   "Backspace"             ),
    SHORTCUT("TAKE_SCREENSHOT"          ,   "Ctrl+Shift+X"          ),
    SHORTCUT("SCREENSHOT_HISTORY"       ,   "Alt+Shift+X"           ),
#else
    SHORTCUT("TYPE_DELETE_CURRENT_TOOL" ,   "Delete"                ),
#endif
    SHORTCUT("TYPE_PIN"                 ,                           ),
    SHORTCUT("TYPE_SIZEINCREASE"        ,                           ),
    SHORTCUT("TYPE_SIZEDECREASE"        ,                           ),
    SHORTCUT("TYPE_CIRCLECOUNT"         ,                           ),
    // AIShot: the AI search button is click-only, so it has no default key.
    // The entry still has to exist: ConfigHandler::assertKeyRecognized() sets
    // the global "configuration has an error" state for any key that is not
    // listed here, and the config window / capture toolbar look up the shortcut
    // of every iterable tool button. Without this line, opening Configuration
    // disables every setting and reports a config file error.
    SHORTCUT("TYPE_AISEARCH"            ,                           ),
    SHORTCUT("TYPE_HANGROPE"           ,                           ),
    // Scroll capture is click-only as well, but every iterable tool needs an
    // entry here or the whole config is flagged as erroneous.
    SHORTCUT("TYPE_SCROLL"             ,                           ),
    // In-place translation: click-only, entry required for config validation.
    SHORTCUT("TYPE_TRANSLATE"          ,                           ),
    // Plain OCR text panel: click-only as well.
    SHORTCUT("TYPE_TEXT_OCR"           ,                           ),
    SHORTCUT("TYPE_CLOSE_ACTIVE_PIN_WINDOW"      ,   "Ctrl+Q"                ),
};
// clang-format on

// CLASS CONFIGHANDLER

namespace {

// Portable folders (the zip/share distribution) keep their settings beside
// the executable, so the folder is self-contained: no profile writes and a
// fresh folder always starts with the welcome wizard. A folder counts as
// portable when the exe sits next to a portable.flag marker or an aishot.ini.
// USE_PORTABLE_CONFIG builds force it unconditionally.
bool usePortableConfig()
{
#ifdef USE_PORTABLE_CONFIG
    return true;
#else
    const QString dir = qApp->applicationDirPath();
    return QFile::exists(dir + QStringLiteral("/portable.flag")) ||
           QFile::exists(dir + QStringLiteral("/aishot.ini"));
#endif
}

QString configIniPath()
{
    if (usePortableConfig()) {
        return qApp->applicationDirPath() + QStringLiteral("/aishot.ini");
    }
    // Ask QSettings where the UserScope ini lives instead of guessing: the
    // location has to stay identical to the stock constructor (roaming
    // profile on Windows). The parent directory is created explicitly: the
    // path constructor, unlike the UserScope one, does not create it.
    const QSettings probe(QSettings::IniFormat,
                          QSettings::UserScope,
                          qApp->organizationName(),
                          qApp->applicationName());
    const QString path = probe.fileName();
    QDir().mkpath(QFileInfo(path).absolutePath());
    return path;
}

} // namespace

ConfigHandler::ConfigHandler()
  : m_settings(configIniPath(), QSettings::IniFormat)
{
    static bool firstInitialization = true;
    if (firstInitialization) {
        // check for error every time the file changes
        m_configWatcher.reset(new QFileSystemWatcher());
        ensureFileWatched();
        QObject::connect(m_configWatcher.data(),
                         &QFileSystemWatcher::fileChanged,
                         [](const QString& fileName) {
                             emit getInstance()->fileChanged();

                             if (QFile(fileName).exists()) {
                                 m_configWatcher->addPath(fileName);
                             }
                             if (m_skipNextErrorCheck) {
                                 m_skipNextErrorCheck = false;
                                 return;
                             }
                             ConfigHandler().checkAndHandleError();
                             if (!QFile(fileName).exists()) {
                                 // File watcher stops watching a deleted file.
                                 // Next time the config is accessed, force it
                                 // to check for errors (and watch again).
                                 m_errorCheckPending = true;
                             }
                         });
    }
    firstInitialization = false;
}

/// Serves as an object to which slots can be connected.
ConfigHandler* ConfigHandler::getInstance()
{
    static ConfigHandler config;
    return &config;
}

// SPECIAL CASES

bool ConfigHandler::startupLaunch()
{
    bool res = value(QStringLiteral("startupLaunch")).toBool();
    if (res != verifyLaunchFile()) {
        setStartupLaunch(res);
    }
    return res;
}

void ConfigHandler::setStartupLaunch(const bool start)
{
    if (start == value(QStringLiteral("startupLaunch")).toBool()) {
        return;
    }
    setValue(QStringLiteral("startupLaunch"), start);
#if defined(Q_OS_MACOS)
    /* TODO - there should be more correct way via API, but didn't find it
     without extra dependencies, there should be something like that:
     https://stackoverflow.com/questions/3358410/programmatically-run-at-startup-on-mac-os-x
     But files with this features differs on different MacOS versions and it
     doesn't work not on a BigSur at lease.
     */
    QProcess process;
    if (start) {
        process.start("osascript",
                      QStringList()
                        << "-e"
                        << "tell application \"System Events\" to make login "
                           "item at end with properties {name: "
                           "\"Flameshot\",path:\"/Applications/"
                           "flameshot.app\", hidden:false}");
    } else {
        process.start("osascript",
                      QStringList() << "-e"
                                    << "tell application \"System Events\" to "
                                       "delete login item \"Flameshot\"");
    }
    if (!process.waitForFinished()) {
        qWarning() << "Login items is changed. " << process.errorString();
    } else {
        qWarning() << "Unable to change login items, error:"
                   << process.readAll();
    }
#elif defined(Q_OS_UNIX)
    QString path =
      QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
      "/autostart/";
    QDir autostartDir(path);
    if (!autostartDir.exists()) {
        autostartDir.mkpath(".");
    }

    QFile file(path + "Flameshot.desktop");
    if (start) {
        if (file.open(QIODevice::WriteOnly)) {
            QByteArray data("[Desktop Entry]\nName=flameshot\nIcon=flameshot"
                            "\nExec=flameshot\nTerminal=false\nType=Application"
                            "\nX-GNOME-Autostart-enabled=true\n");
            file.write(data);
        }
    } else {
        file.remove();
    }
#elif defined(Q_OS_WIN)
    QSettings bootUpSettings(
      "HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run",
      QSettings::NativeFormat);
    // set workdir for flameshot on startup
    QSettings bootUpPath(
      "HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App "
      "Paths",
      QSettings::NativeFormat);
    if (start) {
        QString app_path =
          QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        bootUpSettings.setValue(
          "AIShot", QStringLiteral("\"%1\" --start-in-tray").arg(app_path));

        // set application workdir
        bootUpPath.beginGroup(QFileInfo(app_path).fileName());
        bootUpPath.setValue("Path", QCoreApplication::applicationDirPath());
        bootUpPath.endGroup();

    } else {
        bootUpSettings.remove("AIShot");

        // remove application workdir
        bootUpPath.beginGroup(
          QFileInfo(QCoreApplication::applicationFilePath()).fileName());
        bootUpPath.remove("");
        bootUpPath.endGroup();
    }
    bootUpSettings.sync();
    bootUpPath.sync();
#endif
}

void ConfigHandler::setAllTheButtons()
{
    QList<CaptureTool::Type> buttonlist =
      CaptureToolButton::getIterableButtonTypes();
    setValue(QStringLiteral("buttons"), QVariant::fromValue(buttonlist));
}

void ConfigHandler::setToolSize(CaptureTool::Type toolType, int size)
{
    if (toolType == CaptureTool::TYPE_TEXT) {
        setDrawFontSize(size);
    } else if (toolType == CaptureTool::TYPE_RECTANGLE) {
        setDrawRectangleSize(size);
    } else if (toolType == CaptureTool::TYPE_MARKER) {
        setDrawMarkerSize(size);
    } else if (toolType == CaptureTool::TYPE_PIXELATE) {
        setDrawPixelateSize(size);
    } else if (toolType == CaptureTool::TYPE_CIRCLECOUNT) {
        setDrawCircleCounterSize(size);
    } else {
        // All other tools are sharing the same size. CaptureTool::NONE lands
        // here too: no tool button is active, but the size still belongs to
        // the shared bucket, which is what toolSize() returns for NONE.
        setDrawThickness(size);
    }
}

int ConfigHandler::toolSize(CaptureTool::Type toolType)
{
    if (toolType == CaptureTool::TYPE_TEXT) {
        return drawFontSize();
    } else if (toolType == CaptureTool::TYPE_RECTANGLE) {
        return drawRectangleSize();
    } else if (toolType == CaptureTool::TYPE_MARKER) {
        return drawMarkerSize();
    } else if (toolType == CaptureTool::TYPE_PIXELATE) {
        return drawPixelateSize();
    } else if (toolType == CaptureTool::TYPE_CIRCLECOUNT) {
        return drawCircleCounterSize();
    } else {
        // All other tools are sharing the same size
        return drawThickness();
    }
}

// DEFAULTS

QString ConfigHandler::filenamePatternDefault()
{
    return QStringLiteral("%F_%H-%M");
}

void ConfigHandler::setDefaultSettings()
{
    for (const auto& key : m_settings.allKeys()) {
        if (isShortcut(key)) {
            // Do not reset Shortcuts
            continue;
        }
        m_settings.remove(key);
    }
    m_settings.sync();
}

QString ConfigHandler::configFilePath() const
{
    return m_settings.fileName();
}

// GENERIC GETTERS AND SETTERS

bool ConfigHandler::setShortcut(const QString& actionName,
                                const QString& shortcut)
{
    qDebug() << actionName;
    static QVector<QKeySequence> reservedShortcuts = {
#if defined(Q_OS_MACOS)
        Qt::CTRL | Qt::Key_Backspace,
        Qt::Key_Escape,
#else
        Qt::Key_Backspace,
        Qt::Key_Escape,
#endif
    };

    if (hasError()) {
        return false;
    }

    bool errorFlag = false;

    m_settings.beginGroup(CONFIG_GROUP_SHORTCUTS);
    if (shortcut.isEmpty()) {
        setValue(actionName, "");
    } else if (reservedShortcuts.contains(QKeySequence(shortcut))) {
        // do not allow to set reserved shortcuts
        errorFlag = true;
    } else {
        errorFlag = false;
        // Make no difference for Return and Enter keys
        QString newShortcut = KeySequence().value(shortcut).toString();
        for (auto& otherAction : m_settings.allKeys()) {
            if (actionName == otherAction) {
                continue;
            }
            QString existingShortcut =
              KeySequence().value(m_settings.value(otherAction)).toString();
            if (newShortcut == existingShortcut) {
                errorFlag = true;
                goto done;
            }
        }
        m_settings.setValue(actionName, KeySequence().value(shortcut));
    }
done:
    m_settings.endGroup();
    return !errorFlag;
}

QString ConfigHandler::shortcut(const QString& actionName)
{
    QString setting = CONFIG_GROUP_SHORTCUTS "/" + actionName;
    QString shortcut = value(setting).toString();
    if (!m_settings.contains(setting)) {
        // The action uses a shortcut that is a flameshot default
        // (not set explicitly by user)
        m_settings.beginGroup(CONFIG_GROUP_SHORTCUTS);
        for (auto& otherAction : m_settings.allKeys()) {
            if (m_settings.value(otherAction) == shortcut) {
                // We found an explicit shortcut - it will take precedence
                m_settings.endGroup();
                return {};
            }
        }
        m_settings.endGroup();
    }
    return shortcut;
}

void ConfigHandler::setValue(const QString& key, const QVariant& value)
{
    assertKeyRecognized(key);
    if (!hasError()) {
        // don't let the file watcher initiate another error check
        m_skipNextErrorCheck = true;
        auto val = valueHandler(key)->representation(value);
        m_settings.setValue(key, val);
    }
}

QVariant ConfigHandler::value(const QString& key) const
{
    assertKeyRecognized(key);

    auto val = m_settings.value(key);

    auto handler = valueHandler(key);

    // Check the value for semantic errors
    if (val.isValid() && !handler->check(val)) {
        setErrorState(true);
    }
    if (m_hasError) {
        return handler->fallback();
    }

    return handler->value(val);
}

void ConfigHandler::remove(const QString& key)
{
    m_settings.remove(key);
}

void ConfigHandler::resetValue(const QString& key)
{
    m_settings.setValue(key, valueHandler(key)->fallback());
}

QSet<QString>& ConfigHandler::recognizedGeneralOptions()
{
    auto keys = ::recognizedGeneralOptions.keys();
    static QSet<QString> options = QSet<QString>(keys.begin(), keys.end());
    return options;
}

QSet<QString>& ConfigHandler::recognizedShortcutNames()
{
    auto keys = recognizedShortcuts.keys();
    static QSet<QString> names = QSet<QString>(keys.begin(), keys.end());
    return names;
}

/**
 * @brief Return keys from group `group`.
 * Use CONFIG_GROUP_GENERAL (General) for general settings.
 */
QSet<QString> ConfigHandler::keysFromGroup(const QString& group) const
{
    QSet<QString> keys;
    for (const QString& key : m_settings.allKeys()) {
        if (group == CONFIG_GROUP_GENERAL && !key.contains('/')) {
            keys.insert(key);
        } else if (key.startsWith(group + "/")) {
            keys.insert(baseName(key));
        }
    }
    return keys;
}

// ERROR HANDLING

bool ConfigHandler::checkForErrors(AbstractLogger* log) const
{
    return checkUnrecognizedSettings(log) && checkShortcutConflicts(log) &&
           checkSemantics(log);
}

/**
 * @brief Parse the config to find settings with unrecognized names.
 * @return Whether the config passes this check.
 *
 * @note An unrecognized option is one that is not included in
 * `recognizedGeneralOptions` or `recognizedShortcutNames` depending on the
 * group the option belongs to.
 */
bool ConfigHandler::checkUnrecognizedSettings(AbstractLogger* log,
                                              QList<QString>* offenders) const
{
    // sort the config keys by group
    QSet<QString> generalKeys = keysFromGroup(CONFIG_GROUP_GENERAL),
                  shortcutKeys = keysFromGroup(CONFIG_GROUP_SHORTCUTS),
                  recognizedGeneralKeys = recognizedGeneralOptions(),
                  recognizedShortcutKeys = recognizedShortcutNames();

    // subtract recognized keys
    generalKeys.subtract(recognizedGeneralKeys);
    shortcutKeys.subtract(recognizedShortcutKeys);

    // what is left are the unrecognized keys - hopefully empty
    bool ok = generalKeys.isEmpty() && shortcutKeys.isEmpty();
    if (log != nullptr || offenders != nullptr) {
        for (const QString& key : generalKeys) {
            if (log) {
                *log << tr("Unrecognized setting: '%1'\n").arg(key);
            }
            if (offenders) {
                offenders->append(key);
            }
        }
        for (const QString& key : shortcutKeys) {
            if (log) {
                *log << tr("Unrecognized shortcut name: '%1'.\n").arg(key);
            }
            if (offenders) {
                offenders->append(CONFIG_GROUP_SHORTCUTS "/" + key);
            }
        }
    }
    return ok;
}

/**
 * @brief Check if there are multiple actions with the same shortcut.
 * @return Whether the config passes this check.
 *
 * @note It is not considered a conflict if action A uses shortcut S because it
 * is the flameshot default (not because the user explicitly configured it), and
 * action B uses the same shortcut.
 */
bool ConfigHandler::checkShortcutConflicts(AbstractLogger* log) const
{
    bool ok = true;
    m_settings.beginGroup(CONFIG_GROUP_SHORTCUTS);
    QStringList shortcuts = m_settings.allKeys();
    QStringList reportedInLog;
    for (auto key1 = shortcuts.begin(); key1 != shortcuts.end(); ++key1) {
        for (auto key2 = key1 + 1; key2 != shortcuts.end(); ++key2) {
            // values stored in variables are useful when running debugger
            QString value1 = m_settings.value(*key1).toString(),
                    value2 = m_settings.value(*key2).toString();
            // The check will pass if:
            // - one shortcut is empty (the action doesn't use a shortcut)
            // - or one of the settings is not found in m_settings, i.e.
            //   user wants to use flameshot's default shortcut for the action
            // - or the shortcuts for both actions are different
            if (!(value1.isEmpty() || !m_settings.contains(*key1) ||
                  !m_settings.contains(*key2) || value1 != value2)) {
                ok = false;
                if (log == nullptr) {
                    break;
                } else if (!reportedInLog.contains(*key1) && // No duplicate
                           !reportedInLog.contains(*key2)) { // log entries
                    reportedInLog.append(*key1);
                    reportedInLog.append(*key2);
                    *log << tr("Shortcut conflict: '%1' and '%2' "
                               "have the same shortcut: %3\n")
                              .arg(*key1, *key2, value1);
                }
            }
        }
    }
    m_settings.endGroup();
    return ok;
}

/**
 * @brief Check each config value semantically.
 * @param log Destination for error log output.
 * @param offenders Destination for the semantically invalid keys.
 * @return Whether the config passes this check.
 */
bool ConfigHandler::checkSemantics(AbstractLogger* log,
                                   QList<QString>* offenders) const
{
    QStringList allKeys = m_settings.allKeys();
    bool ok = true;
    for (const QString& key : allKeys) {
        // Test if the key is recognized
        if (!recognizedGeneralOptions().contains(key) &&
            (!isShortcut(key) ||
             !recognizedShortcutNames().contains(baseName(key)))) {
            continue;
        }
        QVariant val = m_settings.value(key);
        auto valueHandler = this->valueHandler(key);
        if (val.isValid() && !valueHandler->check(val)) {
            // Key does not pass the check
            ok = false;
            if (log == nullptr && offenders == nullptr) {
                break;
            }
            if (log != nullptr) {
                *log << tr("Bad value in '%1'. Expected: %2\n")
                          .arg(key, valueHandler->expected());
            }
            if (offenders != nullptr) {
                offenders->append(key);
            }
        }
    }
    return ok;
}

/**
 * @brief Parse the configuration to find any errors in it.
 *
 * If the error state changes as a result of the check, it will perform the
 * appropriate action, e.g. notify the user.
 *
 * @see ConfigHandler::setErrorState for all the actions.
 */
void ConfigHandler::checkAndHandleError() const
{
    if (!QFile(m_settings.fileName()).exists()) {
        setErrorState(false);
    } else {
        setErrorState(!checkForErrors());
    }

    ensureFileWatched();
}

/**
 * @brief Update the tracked error state of the config.
 * @param error The new error state.
 *
 * The error state is tracked so that signals are not emitted and the user is
 * not spammed every time the config file changes. Instead, only changes in
 * error state get reported.
 */
void ConfigHandler::setErrorState(bool error) const
{
    bool hadError = m_hasError;
    m_hasError = error;
    // Notify user every time m_hasError changes
    if (!hadError && m_hasError) {
        QString msg = errorMessage();
        AbstractLogger::error() << msg;
        emit getInstance()->error();
    } else if (hadError && !m_hasError) {
        auto msg =
          tr("You have successfully resolved the configuration error.");
        AbstractLogger::info() << msg;
        emit getInstance()->errorResolved();
    }
}

/**
 * @brief Return if the config contains an error.
 *
 * If an error check is due, it will be performed.
 */
bool ConfigHandler::hasError() const
{
    if (m_errorCheckPending) {
        checkAndHandleError();
        m_errorCheckPending = false;
    }
    return m_hasError;
}

/// Error message that can be used by other classes as well
QString ConfigHandler::errorMessage() const
{
    return tr(
      "The configuration contains an error. Open configuration to resolve.");
}

void ConfigHandler::ensureFileWatched() const
{
    QFile file(m_settings.fileName());
    if (!file.exists()) {
        if (file.open(QFileDevice::WriteOnly)) {
            file.close();
        }
    }
    if (m_configWatcher != nullptr && m_configWatcher->files().isEmpty() &&
        qApp != nullptr // ensures that the organization name can be accessed
    ) {
        m_configWatcher->addPath(m_settings.fileName());
    }
}

/**
 * @brief Obtain a `ValueHandler` for the config option with the given key.
 * @return Smart pointer to the handler.
 *
 * @note If the key is from the CONFIG_GROUP_GENERAL (General) group, the
 * `recognizedGeneralOptions` map is looked up. If it is from
 * CONFIG_GROUP_SHORTCUTS (Shortcuts), a generic `KeySequence` value handler is
 * returned.
 */
QSharedPointer<ValueHandler> ConfigHandler::valueHandler(
  const QString& key) const
{
    QSharedPointer<ValueHandler> handler;
    if (isShortcut(key)) {
        handler = recognizedShortcuts.value(
          baseName(key), QSharedPointer<KeySequence>(new KeySequence()));
    } else { // General group
        handler = ::recognizedGeneralOptions.value(key);
    }
    return handler;
}

/**
 * This is used so that we can check if there is a mismatch between a config key
 * and its getter function.
 * Debug: throw an exception; Release: set error state
 */
void ConfigHandler::assertKeyRecognized(const QString& key) const
{
    bool recognized = isShortcut(key)
                        ? recognizedShortcutNames().contains(baseName(key))
                        : ::recognizedGeneralOptions.contains(key);
    if (!recognized) {
#if defined(QT_DEBUG)
        // This should never happen, but just in case
        throw std::logic_error(
          tr("Bad config key '%1' in ConfigHandler. Please report "
             "this as a bug.")
            .arg(key)
            .toStdString());
#else
        // AIShot: name the offending key. Without this the only symptom is a
        // generic "the configuration contains an error" banner, which sends
        // everyone hunting through the .ini for a problem that is in the code.
        qWarning().noquote() << "ConfigHandler: unrecognized key" << key
                             << "- error state set";
        setErrorState(true);
#endif
    }
}

bool ConfigHandler::isShortcut(const QString& key) const
{
    return m_settings.group() == QStringLiteral(CONFIG_GROUP_SHORTCUTS) ||
           key.startsWith(QStringLiteral(CONFIG_GROUP_SHORTCUTS "/"));
}

QString ConfigHandler::baseName(const QString& key) const
{
    return QFileInfo(key).baseName();
}

// STATIC MEMBER DEFINITIONS

bool ConfigHandler::m_hasError = false;
bool ConfigHandler::m_errorCheckPending = true;
bool ConfigHandler::m_skipNextErrorCheck = false;

QSharedPointer<QFileSystemWatcher> ConfigHandler::m_configWatcher;
