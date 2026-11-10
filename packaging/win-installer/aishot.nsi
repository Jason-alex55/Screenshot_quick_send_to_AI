; AIShot Windows installer (NSIS 3.x, Unicode)
;
; Usage (from any directory):
;   makensis /DVERSION=15.0.0 /DPAYLOAD=... /DOUTFILE=... aishot.nsi
; Defaults assume the layout of this project:
;   <root>/flameshot/packaging/win-installer/aishot.nsi
;   <root>/releases/AIShot-M3-2026-11-10/      <- windeployqt output (payload)
;   <root>/releases/AIShot-Setup-15.0.0-M3.exe <- output
;
; The installer is per-user (no UAC): it installs into
; %LOCALAPPDATA%\Programs\AIShot, because AIShot keeps its configuration,
; autostart entry and WebView2 profile under HKCU / %APPDATA% anyway.

Unicode true
SetCompressor /SOLID lzma
SetCompressorDictSize 64

!ifndef VERSION
  !define VERSION "15.0.0"
!endif
!ifndef PAYLOAD
  !define PAYLOAD "..\..\..\releases\AIShot-M3-2026-11-10"
!endif
!ifndef OUTFILE
  !define OUTFILE "..\..\..\releases\AIShot-Setup-15.0.0-M3.exe"
!endif

!define APP_NAME "AIShot"
!define APP_EXE "flameshot.exe"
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
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_LANGUAGE "English"

LangString WELCOME_TITLE ${LANG_SIMPCHINESE} "欢迎安装 AIShot"
LangString WELCOME_TITLE ${LANG_ENGLISH} "Welcome to AIShot"
LangString WELCOME_TEXT ${LANG_SIMPCHINESE} "AIShot 是一个截图 + AI 问答工具：框选屏幕后一键发给 DeepSeek 或豆包的网页版，在同一个窗口里继续追问。$\r$\n$\r$\n安装到当前用户目录，不需要管理员权限。"
LangString WELCOME_TEXT ${LANG_ENGLISH} "AIShot grabs a region of your screen and sends it to DeepSeek or Doubao in an embedded browser, so you can keep asking questions in the same window.$\r$\n$\r$\nInstalls for the current user; no administrator rights needed."
LangString FINISH_RUN ${LANG_SIMPCHINESE} "立即运行 AIShot"
LangString FINISH_RUN ${LANG_ENGLISH} "Run AIShot now"
LangString FINISH_LINK ${LANG_SIMPCHINESE} "访问项目主页"
LangString FINISH_LINK ${LANG_ENGLISH} "Visit the project page"
LangString SEC_MAIN ${LANG_SIMPCHINESE} "AIShot 主程序（必需）"
LangString SEC_MAIN ${LANG_ENGLISH} "AIShot application (required)"
LangString SEC_DESKTOP ${LANG_SIMPCHINESE} "创建桌面快捷方式"
LangString SEC_DESKTOP ${LANG_ENGLISH} "Create a desktop shortcut"
LangString SEC_MAIN_DESC ${LANG_SIMPCHINESE} "程序文件、Qt 运行库、翻译与许可证。约 45 MB。"
LangString SEC_MAIN_DESC ${LANG_ENGLISH} "Program files, Qt runtime, translations and license. About 45 MB."
LangString ASK_CLOSE ${LANG_SIMPCHINESE} "安装前需要关闭正在运行的 AIShot，继续吗？"
LangString ASK_CLOSE ${LANG_ENGLISH} "AIShot must be closed before installing. Continue?"
LangString NEED_WEBVIEW ${LANG_SIMPCHINESE} "未检测到 Microsoft Edge WebView2 运行时。$\r$\n$\r$\nAIShot 依赖它显示 DeepSeek / 豆包 网页（Windows 11 已内置，Windows 10 可能需要手动安装）。$\r$\n$\r$\n现在打开官方下载页吗？安装完 AIShot 后请先装它，否则 AI 页面无法显示。"
LangString NEED_WEBVIEW ${LANG_ENGLISH} "Microsoft Edge WebView2 Runtime was not found.$\r$\n$\r$\nAIShot needs it to display DeepSeek / Doubao (bundled with Windows 11; Windows 10 may need it installed).$\r$\n$\r$\nOpen the official download page now?"
LangString ASK_REMOVE_DATA ${LANG_SIMPCHINESE} "是否同时删除 AIShot 的配置、登录状态和网页数据？$\r$\n$\r$\n选择「否」会保留这些数据，重新安装后可以直接接着用。"
LangString ASK_REMOVE_DATA ${LANG_ENGLISH} "Also delete AIShot settings, sign-in state and web data?$\r$\n$\r$\nChoose No to keep them for a later reinstall."

Function .onInit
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

Section "$(SEC_MAIN)" SecMain
  SectionIn RO

  ${IfNot} ${Silent}
    MessageBox MB_OKCANCEL|MB_ICONEXCLAMATION "$(ASK_CLOSE)" IDOK +2
    Abort
  ${EndIf}

  ; The window lives in the tray and does not exit on WM_CLOSE, so kill it.
  nsExec::Exec 'taskkill /F /IM ${APP_EXE}'

  SetOutPath "$INSTDIR"
  File /r "${PAYLOAD}\*.*"

  WriteUninstaller "$INSTDIR\Uninstall.exe"

  CreateDirectory "$SMPROGRAMS"
  CreateShortCut "$SMPROGRAMS\AIShot.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0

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

Section "$(SEC_DESKTOP)" SecDesktop
  CreateShortCut "$DESKTOP\AIShot.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecMain} "$(SEC_MAIN_DESC)"
!insertmacro MUI_FUNCTION_DESCRIPTION_END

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
