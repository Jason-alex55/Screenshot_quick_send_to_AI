; AIShot Windows installer (NSIS 3.x, Unicode)
;
; Usage (from any directory):
;   python packaging/win-installer/stage_payload.py --installer
; Defaults assume the layout of this project:
;   <root>/packaging/win-installer/aishot.nsi
;   <root>/build/stage05/installer-payload/  <- staged by stage_payload.py
;   <root>/build/stage05/AIShot-Setup-<ver>.exe
;
; The payload built by stage_payload.py contains Qt, onnxruntime, the built-in
; OCR models (models/ocr/*.onnx) and the OCR runtime, but NOT ctranslate2.dll /
; libiomp5md.dll: the local translation runtime is downloaded on demand inside
; AIShot (设置 -> 翻译 -> 本地翻译组件).
;
; Pages: welcome -> license -> install location & options (folder + "create a
; desktop shortcut", merged onto one nsDialogs page) -> install files -> finish.
; There is no separate components page; translation components are not packed
; into the installer and are downloaded on demand inside AIShot.
;
; The installer is per-user (no UAC): it installs into
; %LOCALAPPDATA%\Programs\AIShot, because AIShot keeps its configuration,
; autostart entry and WebView2 profile under HKCU / %APPDATA% anyway.

Unicode true
SetCompressor /SOLID lzma
SetCompressorDictSize 64

!ifndef VERSION
  !error "Use stage_payload.py --installer to supply the CMake version."
!endif
!ifndef PAYLOAD
  !define PAYLOAD "..\..\build\stage05\installer-payload"
!endif
!ifndef OUTFILE
  !define OUTFILE "..\..\build\stage05\AIShot-Setup-${VERSION}.exe"
!endif

; Guard against shipping the old downloadable translation runtime in the
; basic package, or staging an incomplete folder.
!if /FileExists "${PAYLOAD}\ctranslate2.dll"
  !error "Payload must not contain ctranslate2.dll (downloadable local translation component)."
!endif
!if /FileExists "${PAYLOAD}\libiomp5md.dll"
  !error "Payload must not contain libiomp5md.dll (downloadable local translation component)."
!endif
!if /FileExists "${PAYLOAD}\aishot.ini"
  !error "Payload must not contain aishot.ini (user configuration)."
!endif
!if /FileExists "${PAYLOAD}\portable.flag"
  !error "Portable marker in installer payload."
!endif
!if ! /FileExists "${PAYLOAD}\models\ocr\rec.onnx"
  !error "Missing OCR recognition model."
!endif
!if ! /FileExists "${PAYLOAD}\models\ocr\det.onnx"
  !error "Payload is missing built-in OCR models (models\ocr\det.onnx). Run stage_payload.py first."
!endif

!define APP_NAME "AIShot"
!define APP_EXE "AIShot.exe"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\AIShot"
!define APP_KEY "Software\AIShot"

Name "${APP_NAME} ${VERSION}"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\AIShot"
InstallDirRegKey HKCU "${APP_KEY}" "InstallDir"
RequestExecutionLevel user
BrandingText "${APP_NAME} ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey /LANG=2052 "ProductName" "${APP_NAME}"
VIAddVersionKey /LANG=2052 "FileDescription" "${APP_NAME} 安装程序"
VIAddVersionKey /LANG=2052 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=2052 "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=2052 "LegalCopyright" "GPL-3.0-or-later"

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"
!include "nsDialogs.nsh"

!define MUI_ICON "..\..\data\img\app\flameshot.ico"
!define MUI_UNICON "..\..\data\img\app\flameshot.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "$(WELCOME_TITLE)"
!define MUI_WELCOMEPAGE_TEXT "$(WELCOME_TEXT)"
!define MUI_FINISHPAGE_RUN "$INSTDIR\${APP_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "$(FINISH_RUN)"
!define MUI_FINISHPAGE_LINK "$(FINISH_LINK)"
!define MUI_FINISHPAGE_LINK_LOCATION "https://flameshot.org"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "..\..\LICENSE"
; Install location + desktop shortcut choice share one page; there is no
; separate components page.
Page custom LocationOptionsShow LocationOptionsLeave
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

Var hDirEdit
Var hBrowseButton
Var hDesktopCheck
Var CreateDesktopShortcut

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_LANGUAGE "English"

LangString WELCOME_TITLE ${LANG_SIMPCHINESE} "欢迎安装 AIShot"
LangString WELCOME_TITLE ${LANG_ENGLISH} "Welcome to AIShot"
LangString WELCOME_TEXT ${LANG_SIMPCHINESE} "AIShot 是一个截图 + AI 问答工具：框选屏幕后一键发给 AI 网页版，在同一个窗口里继续追问；内置本地 OCR 与翻译，本地翻译模型可在设置里按需下载。$\r$\n$\r$\n安装到当前用户目录，不需要管理员权限。"
LangString WELCOME_TEXT ${LANG_ENGLISH} "AIShot grabs a region of your screen and sends it to an AI web page in an embedded browser, so you can keep asking questions in the same window. Local OCR and translation are built in; local translation models can be downloaded on demand in Settings.$\r$\n$\r$\nInstalls for the current user; no administrator rights needed."
LangString FINISH_RUN ${LANG_SIMPCHINESE} "立即运行 AIShot"
LangString FINISH_RUN ${LANG_ENGLISH} "Run AIShot now"
LangString FINISH_LINK ${LANG_SIMPCHINESE} "访问项目主页"
LangString FINISH_LINK ${LANG_ENGLISH} "Visit the project page"
LangString SEC_MAIN ${LANG_SIMPCHINESE} "AIShot 主程序（必需）"
LangString SEC_MAIN ${LANG_ENGLISH} "AIShot application (required)"
LangString LOC_TITLE ${LANG_SIMPCHINESE} "选择安装位置"
LangString LOC_TITLE ${LANG_ENGLISH} "Choose Install Location"
LangString LOC_SUBTITLE ${LANG_SIMPCHINESE} "选择 AIShot 的安装文件夹，并决定是否创建桌面快捷方式。"
LangString LOC_SUBTITLE ${LANG_ENGLISH} "Choose the folder to install AIShot in and whether to create a desktop shortcut."
LangString LOC_FOLDER ${LANG_SIMPCHINESE} "安装到文件夹："
LangString LOC_FOLDER ${LANG_ENGLISH} "Install to folder:"
LangString LOC_BROWSE ${LANG_SIMPCHINESE} "浏览..."
LangString LOC_BROWSE ${LANG_ENGLISH} "Browse..."
LangString LOC_DESKTOP ${LANG_SIMPCHINESE} "创建桌面快捷方式"
LangString LOC_DESKTOP ${LANG_ENGLISH} "Create a desktop shortcut"
LangString LOC_HINT ${LANG_SIMPCHINESE} "安装到当前用户目录，不需要管理员权限。本地翻译模型可在应用内按需下载。"
LangString LOC_HINT ${LANG_ENGLISH} "Installs for the current user; no administrator rights needed. Local translation models can be downloaded on demand inside AIShot."
LangString LOC_BAD_PATH ${LANG_SIMPCHINESE} "请选择一个有效的安装文件夹。"
LangString LOC_BAD_PATH ${LANG_ENGLISH} "Please choose a valid install folder."
LangString ASK_CLOSE ${LANG_SIMPCHINESE} "安装前需要关闭正在运行的 AIShot，继续吗？"
LangString ASK_CLOSE ${LANG_ENGLISH} "AIShot must be closed before installing. Continue?"
LangString NEED_WEBVIEW ${LANG_SIMPCHINESE} "未检测到 Microsoft Edge WebView2 运行时。$\r$\n$\r$\nAIShot 依赖它显示 AI 网页（豆包、DeepSeek 或自定义网站；Windows 11 已内置，Windows 10 可能需要手动安装）。$\r$\n$\r$\n现在打开官方下载页吗？安装完 AIShot 后请先装它，否则 AI 页面无法显示。"
LangString NEED_WEBVIEW ${LANG_ENGLISH} "Microsoft Edge WebView2 Runtime was not found.$\r$\n$\r$\nAIShot needs it to display AI web pages (Doubao, DeepSeek or your own site; bundled with Windows 11; Windows 10 may need it installed).$\r$\n$\r$\nOpen the official download page now?"
LangString ASK_REMOVE_DATA ${LANG_SIMPCHINESE} "是否同时删除 AIShot 的配置、登录状态、网页数据和已下载的本地翻译模型？$\r$\n$\r$\n选择「否」会保留这些数据，重新安装后可以直接接着用。"
LangString ASK_REMOVE_DATA ${LANG_ENGLISH} "Also delete AIShot settings, sign-in state, web data and downloaded local translation models?$\r$\n$\r$\nChoose No to keep them for a later reinstall."

Function .onInit
  ; Silent installs skip the custom page; default to creating the shortcut
  ; like the previous default-checked component did.
  StrCpy $CreateDesktopShortcut "1"

  ; WebView2 is required for the AI pages. Probe both machine and user scope
  ; (32-bit view is redirected to WOW6432Node by Windows).
  ReadRegStr $0 HKLM "SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}" "pv"
  ReadRegStr $1 HKCU "Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}" "pv"
  ${If} $0 == ""
  ${AndIf} $1 == ""
    ${IfNot} ${Silent}
      MessageBox MB_YESNO|MB_ICONINFORMATION "$(NEED_WEBVIEW)" IDNO +2
      ExecShell "open" "https://go.microsoft.com/fwlink/p/?LinkId=2124703"
    ${EndIf}
  ${EndIf}
FunctionEnd

; Install folder + desktop shortcut checkbox on one page.
Function LocationOptionsShow
  !insertmacro MUI_HEADER_TEXT "$(LOC_TITLE)" "$(LOC_SUBTITLE)"

  nsDialogs::Create 1018
  Pop $0
  ${If} $0 == error
    Abort
  ${EndIf}

  ${NSD_CreateLabel} 0 0 100% 12u "$(LOC_FOLDER)"
  Pop $0
  ${NSD_CreateText} 0 14u 74% 13u "$INSTDIR"
  Pop $hDirEdit
  ${NSD_CreateButton} 76% 14u 24% 13u "$(LOC_BROWSE)"
  Pop $hBrowseButton
  ${NSD_OnClick} $hBrowseButton LocationBrowse

  ${NSD_CreateCheckbox} 0 36u 100% 12u "$(LOC_DESKTOP)"
  Pop $hDesktopCheck
  ${NSD_Check} $hDesktopCheck

  ${NSD_CreateLabel} 0 56u 100% 30u "$(LOC_HINT)"
  Pop $0

  nsDialogs::Show
FunctionEnd

Function LocationBrowse
  ${NSD_GetText} $hDirEdit $0
  nsDialogs::SelectFolderDialog "$(LOC_FOLDER)" "$0"
  Pop $0
  ${If} $0 != error
    ${NSD_SetText} $hDirEdit "$0"
  ${EndIf}
FunctionEnd

Function LocationOptionsLeave
  ${NSD_GetText} $hDirEdit $0
  ${If} $0 == ""
    MessageBox MB_OK|MB_ICONEXCLAMATION "$(LOC_BAD_PATH)"
    Abort
  ${EndIf}
  GetFullPathName $1 "$0"
  ${If} $1 == ""
    MessageBox MB_OK|MB_ICONEXCLAMATION "$(LOC_BAD_PATH)"
    Abort
  ${EndIf}
  StrCpy $INSTDIR "$1"

  ${NSD_GetState} $hDesktopCheck $0
  StrCpy $CreateDesktopShortcut "1"
  ${If} $0 == ${BST_UNCHECKED}
    StrCpy $CreateDesktopShortcut "0"
  ${EndIf}
FunctionEnd

Section "$(SEC_MAIN)" SecMain
  SectionIn RO

  ${IfNot} ${Silent}
    MessageBox MB_OKCANCEL|MB_ICONEXCLAMATION "$(ASK_CLOSE)" IDOK +2
    Abort
  ${EndIf}

  ; The window lives in the tray and does not exit on WM_CLOSE, so kill it.
  nsExec::Exec 'taskkill /F /IM ${APP_EXE}'

  ; Whole staged payload: program, Qt, onnxruntime, models\ocr\*.onnx.
  ; ctranslate2.dll / libiomp5md.dll are intentionally absent (on-demand).
  SetOutPath "$INSTDIR"
  File /r "${PAYLOAD}\*.*"

  ; Upgrading from a build that shipped the local translation runtime next to
  ; the exe: remove those stale files so it is managed by the component
  ; downloader like on a clean install (otherwise the app would think the
  ; runtime is still installed).
  Delete "$INSTDIR\ctranslate2.dll"
  Delete "$INSTDIR\libiomp5md.dll"

  WriteUninstaller "$INSTDIR\Uninstall.exe"

  CreateDirectory "$SMPROGRAMS"
  CreateShortCut "$SMPROGRAMS\AIShot.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
  ${If} $CreateDesktopShortcut == "1"
    CreateShortCut "$DESKTOP\AIShot.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
  ${Else}
    Delete "$DESKTOP\AIShot.lnk"
  ${EndIf}

  WriteRegStr HKCU "${APP_KEY}" "InstallDir" "$INSTDIR"
  WriteRegStr HKCU "${APP_KEY}" "Version" "${VERSION}"

  WriteRegStr HKCU "${UNINST_KEY}" "DisplayName" "${APP_NAME}"
  WriteRegStr HKCU "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNINST_KEY}" "Publisher" "${APP_NAME}"
  WriteRegStr HKCU "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\${APP_EXE}"
  WriteRegStr HKCU "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${UNINST_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINST_KEY}" "NoRepair" 1

  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKCU "${UNINST_KEY}" "EstimatedSize" "$0"
SectionEnd

Section "Uninstall"
  nsExec::Exec 'taskkill /F /IM ${APP_EXE}'

  Delete "$SMPROGRAMS\AIShot.lnk"
  Delete "$DESKTOP\AIShot.lnk"

  DeleteRegKey HKCU "${UNINST_KEY}"
  DeleteRegKey HKCU "${APP_KEY}"

  RMDir /r "$INSTDIR"

  ; Configuration (%APPDATA%\AIShot) and the WebView2 profile / logs
  ; (%LOCALAPPDATA%\AIShot). Silent uninstall keeps them (defaults to No).
  MessageBox MB_YESNO|MB_ICONQUESTION "$(ASK_REMOVE_DATA)" IDNO aisht_uninstall_done
  RMDir /r "$APPDATA\AIShot"
  RMDir /r "$LOCALAPPDATA\AIShot"
  aisht_uninstall_done:
SectionEnd
