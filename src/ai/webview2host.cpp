// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "webview2host.h"
#include "ai/ailogging.h"

#ifdef Q_OS_WIN

#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QFile>
#include <QHideEvent>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMimeData>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTimer>
#include <QUrl>
#include <QtGlobal>
#include <algorithm>
#include <functional>
#include <memory>
#include <windows.h>

#include <WebView2.h>

// The runtime does NOT register an environment-options coclass, so
// CoCreateInstance with the documented CLSID fails with REGDB_E_CLASSNOTREG
// (0x80040154) and every browser argument is silently ignored. The SDK ships
// a locally instantiable class instead. That header uses Clang-only
// __attribute__((annotate(...))) behind __has_attribute, which MSVC defines
// but cannot parse; neutralize the attribute only for this include.
#define __attribute__(x)
#include <WebView2EnvironmentOptions.h>
#undef __attribute__

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

WebView2Host::WebView2Host(const QString& userDataFolder, QWidget* parent)
  : QWidget(parent)
  , m_userDataFolder(userDataFolder)
{
    // Force the native window to be created now so the controller can bind.
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_DontCreateNativeAncestors);
    AiLog::debug(QStringLiteral("WebView2Host constructed, folder=") +
                 AiLog::safePath(userDataFolder));
    createController();
}

WebView2Host::~WebView2Host()
{
    if (m_controller) {
        m_controller->Close();
    }
}

void WebView2Host::createController()
{
    const std::wstring folder = m_userDataFolder.toStdWString();

    // Flameshot::gui() parks the conversation window OUTSIDE the virtual
    // desktop during a capture (it stays WS_VISIBLE). Chromium may still treat
    // such a window as occluded, so disable occlusion/background throttling at
    // the browser level. The window is never hidden and IsVisible is never
    // toggled, which is the actual fix for the second-screenshot blank page.
    // IMPORTANT: never pass --disable-gpu / --disable-gpu-compositing here.
    // Software compositing was why earlier "force a repaint" attempts could
    // never restore the surface after a hide/show cycle.
    // Instantiate the SDK's local options class (no COM registration needed).
    // Log the result: a silent failure here would disable the whole fix.
    ComPtr<ICoreWebView2EnvironmentOptions> options =
      Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    if (options) {
        const HRESULT argsHr = options->put_AdditionalBrowserArguments(
          L"--disable-backgrounding-occluded-windows "
          L"--disable-renderer-backgrounding "
          L"--disable-background-timer-throttling "
          L"--disable-features=CalculateNativeWinOcclusion");
        if (SUCCEEDED(argsHr)) {
            AiLog::info(QStringLiteral(
              "anti-backgrounding browser args enabled"));
        } else {
            AiLog::warn(QStringLiteral(
              "put_AdditionalBrowserArguments FAILED, hr=%1")
                          .arg(static_cast<qulonglong>(argsHr), 0, 16));
        }
    } else {
        AiLog::warn(QStringLiteral(
          "environment options unavailable; relying on CDP resume only"));
    }

    auto envCallback = Callback<
      ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
      [this](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
          if (FAILED(result) || !environment) {
              AiLog::warn(QStringLiteral("ENV CREATE FAILED, hr=%1")
                            .arg(static_cast<qulonglong>(result), 0, 16));
              return result;
          }
          m_environment = environment;
          AiLog::debug(QStringLiteral("environment created OK"));

          const HWND host = reinterpret_cast<HWND>(winId());
          AiLog::debug(QStringLiteral("host HWND=%1").arg(
            reinterpret_cast<qulonglong>(host), 0, 16));
          auto controllerCallback =
            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
              [this](HRESULT result,
                     ICoreWebView2Controller* controller) -> HRESULT {
                  if (FAILED(result) || !controller) {
                      AiLog::warn(
                        QStringLiteral("CONTROLLER CREATE FAILED, hr=%1")
                          .arg(static_cast<qulonglong>(result), 0, 16));
                      return result;
                  }
                  m_controller = controller;
                  AiLog::debug(QStringLiteral("controller created OK"));
                  m_controller->get_CoreWebView2(&m_webView);
                  m_controller->put_IsVisible(TRUE);
                  resizeController();

                  // Loading indicator (tab spinner). NavigationStarting is the
                  // only reliable "a page load began" signal: it also fires for
                  // SPA route changes that never complete a full navigation.
                  m_webView->add_NavigationStarting(
                    Callback<ICoreWebView2NavigationStartingEventHandler>(
                      [this](ICoreWebView2*,
                             ICoreWebView2NavigationStartingEventArgs*
                               args) -> HRESULT {
                          LPWSTR uri = nullptr;
                          args->get_Uri(&uri);
                          const QString url =
                            uri ? QString::fromWCharArray(uri) : QString();
                          if (uri) {
                              CoTaskMemFree(uri);
                          }
                          emit navigationStarted(url);
                          return S_OK;
                      }).Get(),
                    nullptr);

                  // SourceChanged tracks the address bar. The provider pages
                  // are SPAs: their URL changes without a NavigationCompleted,
                  // and users expect the bar to follow.
                  m_webView->add_SourceChanged(
                    Callback<ICoreWebView2SourceChangedEventHandler>(
                      [this](ICoreWebView2*,
                             ICoreWebView2SourceChangedEventArgs*) -> HRESULT {
                          const QString url = currentUrl();
                          if (!url.isEmpty()) {
                              emit sourceChanged(url);
                          }
                          return S_OK;
                      }).Get(),
                    nullptr);

                  // Everything the page opens in a "new window" must stay in
                  // the app: target="_blank" links, window.open(), Ctrl+click
                  // and the search boxes of the provider pages all end up here.
                  // Unhandled, WebView2 gives the URL to the system browser and
                  // a separate Edge window pops up over the desktop (reported
                  // 2026-11-09). Cancelling the request and re-opening the URL
                  // as an app tab is the whole fix.
                  m_webView->add_NewWindowRequested(
                    Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                      [this](ICoreWebView2*,
                             ICoreWebView2NewWindowRequestedEventArgs*
                               args) -> HRESULT {
                          // Must be set even when the URL is unusable, or the
                          // system window shows up anyway.
                          args->put_Handled(TRUE);
                          LPWSTR uri = nullptr;
                          args->get_Uri(&uri);
                          const QString url =
                            uri ? QString::fromWCharArray(uri) : QString();
                          if (uri) {
                              CoTaskMemFree(uri);
                          }
                          if (url.isEmpty() ||
                              url == QStringLiteral("about:blank")) {
                              // Scripted popup with no address of its own; it
                              // only works as a real window with window.opener,
                              // which the app deliberately does not provide.
                              AiLog::info(QStringLiteral(
                                "new window request dropped (about:blank)"));
                              return S_OK;
                          }
                          emit newWindowRequested(url);
                          return S_OK;
                      }).Get(),
                    nullptr);

                  // Site favicon for the tab. ICoreWebView2_15 is a newer
                  // interface than the one this project was built against, so
                  // it is optional: if the installed runtime does not expose it
                  // the tab keeps its built-in fallback icon.
                  Microsoft::WRL::ComPtr<ICoreWebView2_15> webView15;
                  if (SUCCEEDED(m_webView.As(&webView15)) && webView15) {
                      webView15->add_FaviconChanged(
                        Callback<ICoreWebView2FaviconChangedEventHandler>(
                          [this](ICoreWebView2* sender,
                                 IUnknown*) -> HRESULT {
                              Microsoft::WRL::ComPtr<ICoreWebView2_15> wv;
                              if (FAILED(sender->QueryInterface(
                                    IID_PPV_ARGS(&wv))) ||
                                  !wv) {
                                  return S_OK;
                              }
                              wv->GetFavicon(
                                COREWEBVIEW2_FAVICON_IMAGE_FORMAT_PNG,
                                Callback<
                                  ICoreWebView2GetFaviconCompletedHandler>(
                                  [this](HRESULT hr,
                                         IStream* stream) -> HRESULT {
                                      if (FAILED(hr) || !stream) {
                                          return S_OK;
                                      }
                                      QByteArray data;
                                      char buffer[4096];
                                      ULONG read = 0;
                                      while (stream->Read(buffer,
                                                          sizeof(buffer),
                                                          &read) == S_OK &&
                                             read > 0) {
                                          data.append(buffer,
                                                      static_cast<int>(read));
                                      }
                                      QPixmap pixmap;
                                      if (!data.isEmpty() &&
                                          pixmap.loadFromData(data)) {
                                          emit faviconChanged(pixmap);
                                      }
                                      return S_OK;
                                  }).Get());
                              return S_OK;
                          }).Get(),
                        nullptr);
                  } else {
                      AiLog::debug(QStringLiteral(
                        "favicon: ICoreWebView2_15 unavailable, using the "
                        "built-in tab icon"));
                  }

                  // Listen for navigation completion so callers can inject
                  // content once the page is loaded.
                  m_webView->add_NavigationCompleted(
                    Callback<ICoreWebView2NavigationCompletedEventHandler>(
                      [this](ICoreWebView2* sender,
                             ICoreWebView2NavigationCompletedEventArgs*
                               args) -> HRESULT {
                          Q_UNUSED(sender)
                          BOOL ok = FALSE;
                          args->get_IsSuccess(&ok);
                          if (ok) {
                              LPWSTR uri = nullptr;
                              m_webView->get_Source(&uri);
                              if (uri) {
                                  const QString url =
                                    QString::fromWCharArray(uri);
                                  emit navigationCompleted(url);
                                  AiLog::info(
                                    QStringLiteral("navigationCompleted: %1")
                                      .arg(AiLog::safeUrl(url)));
                                  CoTaskMemFree(uri);
                              }
                          } else {
                              COREWEBVIEW2_WEB_ERROR_STATUS status;
                              args->get_WebErrorStatus(&status);
                              emit navigationFailed();
                              AiLog::warn(
                                QStringLiteral("navigation FAILED, status=%1")
                                  .arg(static_cast<int>(status)));
                          }
                          return S_OK;
                      }).Get(),
                    nullptr);

                  emit ready();
                  if (!m_pendingUrl.isEmpty()) {
                      m_webView->Navigate(
                        m_pendingUrl.toStdWString().c_str());
                      m_pendingUrl.clear();
                  }

                  // Watch for renderer process crashes so we can recover a
                  // blank page (the controller survives but content is gone).
                  m_webView->add_ProcessFailed(
                    Callback<ICoreWebView2ProcessFailedEventHandler>(
                      [this](ICoreWebView2* sender,
                             ICoreWebView2ProcessFailedEventArgs*
                               args) -> HRESULT {
                          Q_UNUSED(sender)
                          Q_UNUSED(args)
                          AiLog::warn(QStringLiteral(
                            "ProcessFailed (renderer crashed)"));
                          return S_OK;
                      }).Get(),
                    nullptr);

                  // CDP event used by the custom-provider upload-button
                  // fallback: Page.setInterceptFileChooserDialog turns a file
                  // chooser into Page.fileChooserOpened with a backendNodeId,
                  // which DOM.setFileInputFiles can fill without opening a
                  // native dialog.
                  Microsoft::WRL::ComPtr<
                    ICoreWebView2DevToolsProtocolEventReceiver>
                    chooserReceiver;
                  if (SUCCEEDED(m_webView->GetDevToolsProtocolEventReceiver(
                        L"Page.fileChooserOpened", &chooserReceiver)) &&
                      chooserReceiver) {
                      chooserReceiver->add_DevToolsProtocolEventReceived(
                        Callback<
                          ICoreWebView2DevToolsProtocolEventReceivedEventHandler>(
                          [this](ICoreWebView2*,
                                 ICoreWebView2DevToolsProtocolEventReceivedEventArgs*
                                   args) -> HRESULT {
                              if (args == nullptr) {
                                  return S_OK;
                              }
                              LPWSTR json = nullptr;
                              if (SUCCEEDED(
                                    args->get_ParameterObjectAsJson(&json)) &&
                                  json != nullptr) {
                                  m_fileChooserEventJson =
                                    QString::fromWCharArray(json);
                                  CoTaskMemFree(json);
                                  handleFileChooserEvent();
                              }
                              return S_OK;
                          }).Get(),
                        nullptr);
                      Microsoft::WRL::ComPtr<IUnknown> keepAlive;
                      if (SUCCEEDED(chooserReceiver.As(&keepAlive)) &&
                          keepAlive) {
                          m_fileChooserReceiver = keepAlive;
                      }
                  }
                  return S_OK;
              });
          return m_environment->CreateCoreWebView2Controller(
            host, controllerCallback.Get());
      });

    AiLog::debug(
      QStringLiteral(
        "calling CreateCoreWebView2EnvironmentWithOptions, folder=") +
      AiLog::safePath(m_userDataFolder));
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
      nullptr, folder.c_str(), options.Get(), envCallback.Get());
    if (FAILED(hr)) {
        AiLog::warn(
          QStringLiteral(
            "CreateCoreWebView2EnvironmentWithOptions SYNC FAILED, hr=%1")
            .arg(static_cast<qulonglong>(hr), 0, 16));
    }
}

void WebView2Host::navigate(const QString& url)
{
    // Remember which host this view belongs to; injections are only allowed
    // while the page is still on that host.
    m_expectedHost = QUrl(url).host();
    if (m_webView) {
        AiLog::info(QStringLiteral("navigate: ") + AiLog::safeUrl(url));
        m_webView->Navigate(url.toStdWString().c_str());
    } else {
        AiLog::info(QStringLiteral("navigate DEFERRED (no controller): ") +
                    AiLog::safeUrl(url));
        // The controller is created asynchronously; queue the URL and navigate
        // once the environment/controller is ready.
        m_pendingUrl = url;
    }
}

void WebView2Host::reload()
{
    if (m_webView) {
        m_webView->Reload();
    }
}

QString WebView2Host::currentUrl() const
{
    if (!m_webView) {
        return QString();
    }
    LPWSTR uri = nullptr;
    if (FAILED(m_webView->get_Source(&uri)) || !uri) {
        if (uri) {
            CoTaskMemFree(uri);
        }
        return QString();
    }
    const QString url = QString::fromWCharArray(uri);
    CoTaskMemFree(uri);
    return url;
}

void WebView2Host::executeScript(const QString& script)
{
    if (!m_webView) {
        return;
    }
    m_webView->ExecuteScript(script.toStdWString().c_str(), nullptr);
}

bool WebView2Host::isAllowedInjectionTarget() const
{
    if (!m_webView) {
        return false;
    }
    LPWSTR uri = nullptr;
    if (FAILED(m_webView->get_Source(&uri)) || !uri) {
        if (uri) {
            CoTaskMemFree(uri);
        }
        return false;
    }
    const QString host = QUrl(QString::fromWCharArray(uri)).host().toLower();
    CoTaskMemFree(uri);
    // The page may route inside the SPA, but it must stay on the provider's
    // own host family. Allow the bare/www/subdomain aliases a custom site may
    // redirect through (example.com <-> www.example.com <-> chat.example.com),
    // never an unrelated third-party domain reached via an external link.
    const QString expected = m_expectedHost.toLower();
    if (expected.isEmpty() || host.isEmpty()) {
        return false;
    }
    return host == expected || host == QStringLiteral("www.") + expected ||
           expected == QStringLiteral("www.") + host ||
           host.endsWith(QStringLiteral(".") + expected) ||
           expected.endsWith(QStringLiteral(".") + host);
}

namespace {

QString compactJson(const QJsonObject& object)
{
    return QString::fromUtf8(
      QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QString jsStringLiteral(const QString& text)
{
    QJsonArray array;
    array.append(text);
    QString encoded =
      QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
    if (encoded.size() >= 2 && encoded.startsWith(QLatin1Char('[')) &&
        encoded.endsWith(QLatin1Char(']'))) {
        encoded = encoded.mid(1, encoded.size() - 2);
    }
    return encoded;
}

QMimeData* cloneMimeData(const QMimeData* source)
{
    if (source == nullptr) {
        return nullptr;
    }
    auto* copy = new QMimeData();
    const QStringList formats = source->formats();
    for (const QString& format : formats) {
        copy->setData(format, source->data(format));
    }
    return copy;
}

void restoreClipboardLater(QObject* context,
                           std::shared_ptr<QMimeData> backup,
                           int delayMs)
{
    if (!backup) {
        return;
    }
    auto restore = [backup]() {
        QClipboard* clipboard = QApplication::clipboard();
        if (clipboard != nullptr && clipboard->ownsClipboard()) {
            if (QMimeData* copy = cloneMimeData(backup.get())) {
                clipboard->setMimeData(copy);
            }
        }
    };
    if (context != nullptr) {
        QTimer::singleShot(delayMs, context, restore);
    } else {
        QTimer::singleShot(delayMs, restore);
    }
}

// Deep DOM helpers shared by the injection and prompt scripts. Third-party
// chat pages put their real editor / file input in Shadow DOM, inside
// same-origin iframes, or far away from the visible upload button; a plain
// document.querySelector misses all three. Everything is bundled as an IIFE
// with a try/catch in each script so a broken page can never wedge CDP.
const char* const kDeepDomPrelude = R"AISHOT(
  function __aishotDocs(doc, out){
    out.push(doc);
    try{
      var frames=doc.querySelectorAll('iframe');
      for(var i=0;i<frames.length;i++){
        try{var d=frames[i].contentDocument; if(d) __aishotDocs(d,out);}catch(e){}
      }
    }catch(e){}
    return out;
  }
  function __aishotShadowWalk(root,out){
    if(!root||!root.querySelectorAll) return;
    var all=root.querySelectorAll('*');
    for(var i=0;i<all.length;i++){
      var el=all[i];
      if(el.shadowRoot){ out.push(el.shadowRoot); __aishotShadowWalk(el.shadowRoot,out); }
    }
  }
  function __aishotRoots(){
    var docs=__aishotDocs(document,[]); var roots=[];
    for(var i=0;i<docs.length;i++){
      roots.push(docs[i]); var sh=[]; __aishotShadowWalk(docs[i],sh);
      for(var j=0;j<sh.length;j++) roots.push(sh[j]);
    }
    return roots;
  }
  function __aishotAll(sel){
    var roots=__aishotRoots(); var out=[]; var seen=[];
    for(var i=0;i<roots.length;i++){
      var list;
      try{list=roots[i].querySelectorAll(sel);}catch(e){continue;}
      for(var j=0;j<list.length;j++){ if(seen.indexOf(list[j])<0){seen.push(list[j]);out.push(list[j]);} }
    }
    return out;
  }
  function __aishotVisible(el){
    try{
      if(!el||!el.isConnected) return false;
      var r=el.getBoundingClientRect();
      if(r.width<2||r.height<2) return false;
      var st=(el.ownerDocument.defaultView||window).getComputedStyle(el);
      if(st.display==='none'||st.visibility==='hidden'||parseFloat(st.opacity||'1')<0.02) return false;
      return true;
    }catch(e){return false;}
  }
  function __aishotAncestors(el){
    var out=[]; var x=el; var guard=0;
    while(x && guard++<80){
      out.push(x);
      if(x.parentElement){ x=x.parentElement; }
      else { var rn=x.getRootNode?x.getRootNode():null; if(rn&&rn.host) x=rn.host; else break; }
    }
    return out;
  }
  function __aishotDomDistance(a,b){
    var aa=__aishotAncestors(a), bb=__aishotAncestors(b);
    var best=99;
    for(var i=0;i<aa.length;i++){
      var j=bb.indexOf(aa[i]);
      if(j>=0){ best=Math.min(best,i+j); break; }
    }
    return best;
  }
  function __aishotEditors(){
    var candidates=[];
    var els=__aishotAll('textarea,input,[contenteditable],[role="textbox"]');
    for(var i=0;i<els.length;i++){
      var el=els[i];
      var tag=el.tagName;
      var editable=el.isContentEditable===true||el.getAttribute('contenteditable')==='true'||el.getAttribute('contenteditable')==='';
      var textInput=(tag==='TEXTAREA')||(tag==='INPUT'&&/^(text|search|)$/i.test(el.getAttribute('type')||'text'));
      if(!editable&&!textInput&&el.getAttribute('role')!=='textbox') continue;
      if(el.disabled||el.readOnly) continue;
      if(!__aishotVisible(el)) continue;
      candidates.push(el);
    }
    var scored=[];
    for(var k=0;k<candidates.length;k++){
      var e=candidates[k]; var sc=0; var r=e.getBoundingClientRect();
      sc += Math.min(40, (r.width*r.height)/2500);
      if(e.isContentEditable) sc+=45;
      if(e.tagName==='TEXTAREA') sc+=35;
      if(e.getAttribute('role')==='textbox') sc+=12;
      var hint=((e.id||'')+' '+(typeof e.className==='string'?e.className:'')+' '+(e.getAttribute('aria-label')||'')+' '+(e.getAttribute('placeholder')||'')+' '+(e.getAttribute('data-placeholder')||'')+' '+(e.getAttribute('data-testid')||'')).toLowerCase();
      if(/prompt|chat|message|composer|ask|question|editor|reply|input|对话|提问|消息|输入/.test(hint)) sc+=25;
      if(/search|搜索|filter|筛选|email|邮箱|username|用户名|password|密码|login|登录/.test(hint)) sc-=90;
      if(e.closest&&e.closest('header,nav,[role="banner"]')) sc-=40;
      sc += Math.max(0, r.top/Math.max(1, innerHeight))*12;
      if(sc>0) scored.push({el:e,sc:sc});
    }
    scored.sort(function(a,b){return b.sc-a.sc;});
    return scored.map(function(x){return x.el;});
  }
  function __aishotPrepareEditor(){
    var el=window.__aishotPromptEditor;
    if(!el||!el.isConnected){ var eds=__aishotEditors(); el=eds.length?eds[0]:null; window.__aishotPromptEditor=el; }
    if(!el) return null;
    try{el.scrollIntoView({block:'nearest'});}catch(e){}
    try{el.focus({preventScroll:true});}catch(e){try{el.focus();}catch(e2){}}
    try{
      if(el.tagName==='TEXTAREA'||el.tagName==='INPUT'){
        var len=(el.value||'').length; try{el.setSelectionRange(len,len);}catch(e){}
      } else {
        var doc=el.ownerDocument; var sel=doc.getSelection?doc.getSelection():null;
        if(sel){try{var range=doc.createRange(); range.selectNodeContents(el); range.collapse(false); sel.removeAllRanges(); sel.addRange(range);}catch(e){}}
      }
    }catch(e){}
    return el;
  }
  function __aishotPickInput(){
    var inputs=__aishotAll('input[type=file]');
    for(var i=0;i<inputs.length;i++){ try{inputs[i].removeAttribute('data-aishot-file-pick');}catch(e){} }
    if(!inputs.length) return null;
    var editors=__aishotEditors();
    var best=null, bestScore=-1e9;
    for(var j=0;j<inputs.length;j++){
      var inp=inputs[j]; if(inp.disabled) continue;
      var s=0;
      var accept=(inp.getAttribute('accept')||'').toLowerCase();
      if(accept){ if(/image|\.jpe?g|\.png|\.webp|\*/.test(accept)) s+=25; else s-=45; } else s+=10;
      if(inp.hasAttribute('multiple')) s+=3;
      if(inp.hasAttribute('capture')) s-=35;
      var hint=((inp.id||'')+' '+(inp.name||'')+' '+(typeof inp.className==='string'?inp.className:'')+' '+(inp.getAttribute('aria-label')||'')+' '+(inp.getAttribute('title')||'')+' '+(inp.getAttribute('data-testid')||'')).toLowerCase();
      if(/upload|attach|file|image|photo|pic|media|chat|prompt|message|composer|附件|图片|上传/.test(hint)) s+=15;
      if(/avatar|profile|cover|banner|icon|头像|封面|背景/.test(hint)) s-=55;
      var p=inp.parentElement, depth=0;
      while(p && depth++<6){
        var pt=((typeof p.className==='string'?p.className:'')+' '+(p.id||'')+' '+(p.getAttribute('aria-label')||'')).toLowerCase();
        if(/avatar|profile|cover|icon|头像|封面/.test(pt)){ s-=30; break; }
        if(/upload|attach|chat|composer|prompt|message|editor|输入/.test(pt)) s+=10;
        p=p.parentElement;
      }
      if(inp.closest&&inp.closest('header,nav,[role="banner"]')) s-=30;
      if(editors.length){
        var md=99;
        for(var m=0;m<Math.min(editors.length,3);m++){ md=Math.min(md,__aishotDomDistance(inp,editors[m])); }
        s+=Math.max(0, 28 - md*2);
      }
      if(s>bestScore){ bestScore=s; best=inp; }
    }
    if(!best) return null;
    try{best.setAttribute('data-aishot-file-pick','1');}catch(e){}
    window.__aishotPickedInput=best;
    return {el:best, score:bestScore};
  }
)AISHOT";

QString wrappedScript(const QString& body)
{
    return QStringLiteral("(function(){") + QString::fromLatin1(kDeepDomPrelude) +
           QStringLiteral("try{") + body +
           QStringLiteral("}catch(e){return JSON.stringify({ok:false,reason:String(e)});}})()");
}

QString buildPickInputScript()
{
    return wrappedScript(QStringLiteral(
      "var p=__aishotPickInput(); if(!p) return JSON.stringify({ok:false});"
      "var el=p.el;"
      "return JSON.stringify({ok:true,score:p.score,desc:((el.id||'')+' '+(el.name||'')+' '+(typeof el.className==='string'?el.className:'')).slice(0,120)});"));
}

QString buildJsInputScript(const QString& base64)
{
    return wrappedScript(
      QStringLiteral(
        "var el=window.__aishotPickedInput;"
        "if(!el||!el.isConnected) return JSON.stringify({ok:false,reason:'no-input'});"
        "var W=el.ownerDocument.defaultView||window;"
        "var bin=atob('") +
      base64 +
      QStringLiteral(
        "'); var n=bin.length; var u=new Uint8Array(n);"
        "for(var i=0;i<n;i++) u[i]=bin.charCodeAt(i);"
        "var file=new W.File([u],'screenshot.jpg',{type:'image/jpeg'});"
        "var dt=new W.DataTransfer(); dt.items.add(file);"
        "try{el.files=dt.files;}catch(e){return JSON.stringify({ok:false,reason:'assign:'+e});}"
        "var cnt=el.files?el.files.length:0;"
        "if(cnt<1) return JSON.stringify({ok:false,reason:'empty-files'});"
        "try{el.dispatchEvent(new W.Event('input',{bubbles:true,composed:true}));}catch(e){}"
        "try{el.dispatchEvent(new W.Event('change',{bubbles:true,composed:true}));}catch(e){}"
        "return JSON.stringify({ok:true,files:cnt});"));
}

QString buildPasteDropScript(const QString& base64)
{
    return wrappedScript(
      QStringLiteral(
        "var bin=atob('") +
      base64 +
      QStringLiteral(
        "'); var n=bin.length; var u=new Uint8Array(n);"
        "for(var i=0;i<n;i++) u[i]=bin.charCodeAt(i);"
        "var editors=__aishotEditors();"
        "var target=editors.length?editors[0]:(document.activeElement||document.body||document.documentElement);"
        "if(editors.length){try{editors[0].focus();}catch(e){}}"
        "var W=(target.ownerDocument&&target.ownerDocument.defaultView)||window;"
        "var file=new W.File([u],'screenshot.jpg',{type:'image/jpeg'});"
        "var dt=new W.DataTransfer(); dt.items.add(file);"
        "function mk(type){"
        " var ev=null;"
        " try{ if(type==='paste') ev=new W.ClipboardEvent(type,{bubbles:true,cancelable:true,composed:true,clipboardData:dt});"
        "      else ev=new W.DragEvent(type,{bubbles:true,cancelable:true,composed:true,dataTransfer:dt}); }catch(e){ev=null;}"
        " if(!ev) ev=new W.Event(type,{bubbles:true,cancelable:true,composed:true});"
        " try{ if(type==='paste'){ if(!ev.clipboardData) Object.defineProperty(ev,'clipboardData',{value:dt}); }"
        "      else { if(!ev.dataTransfer) Object.defineProperty(ev,'dataTransfer',{value:dt}); } }catch(e){}"
        " return ev;"
        "}"
        "var pasteOk=false; try{pasteOk=!target.dispatchEvent(mk('paste'));}catch(e){}"
        "var dropOk=false;"
        "if(!pasteOk){ try{ target.dispatchEvent(mk('dragenter')); target.dispatchEvent(mk('dragover')); dropOk=!target.dispatchEvent(mk('drop')); }catch(e){} }"
        "return JSON.stringify({ok:pasteOk||dropOk,paste:pasteOk,drop:dropOk,editor:!!editors.length});"));
}

QString buildClickUploadScript()
{
    return wrappedScript(QStringLiteral(
      "var els=__aishotAll('button,[role=\"button\"],label,[role=\"menuitem\"]');"
      "var pos=/upload|attach|add image|add photo|add file|image|photo|picture|file|media|附件|图片|上传|文件|添加图片/i;"
      "var neg=/send|submit|发送|提交|voice|mic|语音|emoji|表情|settings|设置|menu|more|更多|new chat|新对话|search|搜索|close|关闭|cancel|取消|delete|删除/i;"
      "var best=null,bestScore=0,bestDesc='';"
      "for(var i=0;i<els.length;i++){"
      " var el=els[i]; if(!__aishotVisible(el)) continue;"
      " if(el.tagName==='BUTTON'&&(el.type==='submit')) continue;"
      " var txt=((el.getAttribute('aria-label')||'')+' '+(el.getAttribute('title')||'')+' '+(el.getAttribute('data-testid')||'')+' '+(el.id||'')+' '+(typeof el.className==='string'?el.className:'')+' '+(el.innerText||el.textContent||'')).trim().toLowerCase();"
      " if(txt.length>160) txt=txt.slice(0,160);"
      " if(!pos.test(txt)||neg.test(txt)) continue;"
      " var sc=10;"
      " if(/upload|attach|图片|上传|附件/.test(txt)) sc+=20;"
      " if(el.tagName==='BUTTON'||el.getAttribute('role')==='button'||el.tagName==='LABEL') sc+=10;"
      " var eds=__aishotEditors(); if(eds.length) sc+=Math.max(0,18-__aishotDomDistance(el,eds[0])*2);"
      " if(sc>bestScore){bestScore=sc;best=el;bestDesc=txt.slice(0,80);}"
      "}"
      "if(!best) return JSON.stringify({ok:false,reason:'no-upload-control'});"
      "try{best.scrollIntoView({block:'nearest'});}catch(e){}"
      "try{best.click();}catch(e){return JSON.stringify({ok:false,reason:'click:'+e});}"
      "return JSON.stringify({ok:true,desc:bestDesc});"));
}

QString buildFocusEditorScript(const QString& text)
{
    return wrappedScript(QStringLiteral("window.__aishotPromptText=") +
                         jsStringLiteral(text) +
                         QStringLiteral(
                           ";var el=__aishotPrepareEditor();"
                           "if(!el) return JSON.stringify({ok:false,reason:'no-editor'});"
                           "var t=el.value!=null?el.value:(el.innerText||el.textContent||'');"
                           "function norm(s){return String(s||'').replace(/\\s+/g,' ').trim();}"
                           "var found=norm(t).indexOf(norm(window.__aishotPromptText))>=0;"
                           "return JSON.stringify({ok:true,alreadyPresent:found});"));
}

QString buildPromptExecScript(const QString& text)
{
    const QString literal = jsStringLiteral(text);
    return wrappedScript(
      QStringLiteral("window.__aishotPromptText=") + literal +
      QStringLiteral(
        ";var el=__aishotPrepareEditor();"
        "if(!el) return JSON.stringify({ok:false,reason:'no-editor'});"
        "var t=String((el.value!==undefined&&el.value!==null)?el.value:(el.innerText||el.textContent||''));"
        "function norm(s){return String(s||'').replace(/\\s+/g,' ').trim();}"
        "if(norm(t).indexOf(norm(") +
      literal +
      QStringLiteral(
        "))>=0) return JSON.stringify({ok:true,already:true});"
        "var ok=false; try{ok=el.ownerDocument.execCommand('insertText',false,") +
      literal +
      QStringLiteral(");}catch(e){} return JSON.stringify({ok:ok!==false,cmd:!!ok});"));
}

QString buildPromptValueScript(const QString& text)
{
    const QString literal = jsStringLiteral(text);
    return wrappedScript(
      QStringLiteral("window.__aishotPromptText=") + literal +
      QStringLiteral(
        ";var el=__aishotPrepareEditor();"
        "if(!el) return JSON.stringify({ok:false,reason:'no-editor'});"
        "var W=el.ownerDocument.defaultView||window;"
        "var t=String((el.value!==undefined&&el.value!==null)?el.value:(el.innerText||el.textContent||''));"
        "function norm(s){return String(s||'').replace(/\\s+/g,' ').trim();}"
        "if(norm(t).indexOf(norm(") +
      literal +
      QStringLiteral(
        "))>=0) return JSON.stringify({ok:true,already:true});"
        "var tag=el.tagName;"
        "if(tag==='TEXTAREA'||tag==='INPUT'){"
        " var proto=(tag==='TEXTAREA')?W.HTMLTextAreaElement.prototype:W.HTMLInputElement.prototype;"
        " var desc=Object.getOwnPropertyDescriptor(proto,'value');"
        " if(desc&&desc.set){ desc.set.call(el,(el.value||'')+") +
      literal +
      QStringLiteral(
        "); } else { el.value=(el.value||'')+") +
      literal +
      QStringLiteral(
        "); }"
        " try{el.dispatchEvent(new W.InputEvent('input',{bubbles:true,composed:true,inputType:'insertText',data:") +
      literal +
      QStringLiteral(
        "}));}catch(e){try{el.dispatchEvent(new W.Event('input',{bubbles:true}));}catch(e2){}}"
        " try{el.dispatchEvent(new W.Event('change',{bubbles:true}));}catch(e){}"
        "} else {"
        " var doc=el.ownerDocument; var sel=doc.getSelection?doc.getSelection():null; var done=false;"
        " try{ var range=doc.createRange(); range.selectNodeContents(el); range.collapse(false);"
        "      if(sel){sel.removeAllRanges();sel.addRange(range);}"
        "      var node=doc.createTextNode(") +
      literal +
      QStringLiteral(
        "); range.insertNode(node);"
        "      if(sel){range.setStartAfter(node);range.collapse(true);sel.removeAllRanges();sel.addRange(range);}"
        "      done=true; }catch(e){}"
        " if(!done) return JSON.stringify({ok:false,reason:'dom-insert-failed'});"
        " try{el.dispatchEvent(new W.InputEvent('input',{bubbles:true,composed:true,inputType:'insertText',data:") +
      literal +
      QStringLiteral(
        "}));}catch(e){try{el.dispatchEvent(new W.Event('input',{bubbles:true}));}catch(e2){}}"
        "}"
        "return JSON.stringify({ok:true});"));
}

QString buildPromptPasteScript(const QString& text)
{
    const QString literal = jsStringLiteral(text);
    return wrappedScript(
      QStringLiteral("window.__aishotPromptText=") + literal +
      QStringLiteral(
        ";var el=__aishotPrepareEditor();"
        "if(!el) return JSON.stringify({ok:false,reason:'no-editor'});"
        "var t=String((el.value!==undefined&&el.value!==null)?el.value:(el.innerText||el.textContent||''));"
        "function norm(s){return String(s||'').replace(/\\s+/g,' ').trim();}"
        "if(norm(t).indexOf(norm(") +
      literal +
      QStringLiteral(
        "))>=0) return JSON.stringify({ok:true,already:true});"
        "var W=el.ownerDocument.defaultView||window;"
        "var dt=new W.DataTransfer(); dt.setData('text/plain',") +
      literal +
      QStringLiteral(
        ");"
        "var ev=null; try{ev=new W.ClipboardEvent('paste',{bubbles:true,cancelable:true,composed:true,clipboardData:dt});}catch(e){}"
        "if(!ev) ev=new W.Event('paste',{bubbles:true,cancelable:true,composed:true});"
        "try{if(!ev.clipboardData) Object.defineProperty(ev,'clipboardData',{value:dt});}catch(e){}"
        "var accepted=false; try{accepted=!el.dispatchEvent(ev);}catch(e){}"
        "return JSON.stringify({ok:true,accepted:accepted});"));
}

const char* const kPasteWatchScript = R"AISHOT(
(function(){try{
  window.__aishotPasteMutations=0;
  if(window.__aishotPasteObserver){try{window.__aishotPasteObserver.disconnect();}catch(e){}}
  var el=window.__aishotPromptEditor;
  window.__aishotPasteBeforeHtml=el?(el.innerHTML||'').length:-1;
  window.__aishotPasteBeforeText=el?String(el.value!==undefined?el.value:(el.innerText||'')).length:-1;
  window.__aishotPasteBeforeBlobs=document.querySelectorAll('img[src^="blob:"],[class*="attachment"],[class*="upload"]').length;
  var obs=new MutationObserver(function(list){ window.__aishotPasteMutations += list.length; });
  obs.observe(document.documentElement||document,{subtree:true,childList:true});
  window.__aishotPasteObserver=obs;
  return JSON.stringify({ok:true});
}catch(e){return JSON.stringify({ok:false});}})()
)AISHOT";

const char* const kPasteCheckScript = R"AISHOT(
(function(){try{
  var el=window.__aishotPromptEditor;
  var mut=window.__aishotPasteMutations||0;
  var htmlChanged=false;
  if(el&&el.isConnected&&window.__aishotPasteBeforeHtml>=0){
    htmlChanged=((el.innerHTML||'').length!==window.__aishotPasteBeforeHtml);
  }
  var textChanged=false;
  if(el&&el.isConnected&&window.__aishotPasteBeforeText>=0){
    var t=String(el.value!==undefined?el.value:(el.innerText||''));
    textChanged=(t.length!==window.__aishotPasteBeforeText);
  }
  var blobs=document.querySelectorAll('img[src^="blob:"],[class*="attachment"],[class*="upload"]').length;
  var blobsChanged=(window.__aishotPasteBeforeBlobs>=0&&blobs!==window.__aishotPasteBeforeBlobs);
  return JSON.stringify({ok:true,changed:(mut>0||htmlChanged||textChanged||blobsChanged),mut:mut});
}catch(e){return JSON.stringify({ok:false,changed:false});}})()
)AISHOT";

const char* const kVerifyPromptScript = R"AISHOT(
(function(){try{
  var el=window.__aishotPromptEditor;
  var text=window.__aishotPromptText||'';
  if(!el||!el.isConnected) return JSON.stringify({ok:false,reason:'editor-gone'});
  var t=(el.value!==undefined&&el.value!==null)?String(el.value):(el.innerText||el.textContent||'');
  function norm(s){return String(s||'').replace(/\s+/g,' ').trim();}
  var nt=norm(t), nn=norm(text);
  var ok=nn.length>0 && nt.indexOf(nn)>=0;
  return JSON.stringify({ok:ok,len:t.length});
}catch(e){return JSON.stringify({ok:false,reason:String(e)});}})()
)AISHOT";

QString nativePathForCdp(const QString& path)
{
    QString native = path;
    native.replace(QLatin1Char('/'), QLatin1Char('\\'));
    return native;
}

} // namespace

void WebView2Host::injectFile(const QString& filePath, bool custom)
{
    if (!m_webView) {
        AiLog::warn(QStringLiteral("injectFile: no webView (controller gone)"));
        emit fileInjected(QStringLiteral("{\"error\":\"no webView\"}"));
        return;
    }
    if (!isAllowedInjectionTarget()) {
        AiLog::warn(QStringLiteral(
          "injectFile: blocked - current page is not the provider host"));
        emit fileInjected(QStringLiteral("{\"error\":\"blocked host\"}"));
        return;
    }
    // Mark this page as the foreground tab before touching the DOM. A page
    // that was covered by another tab is still in the hidden lifecycle state,
    // and a hidden renderer drops CDP DOM commands instead of queueing them.
    activatePage();
    // A new capture supersedes any auto-send that is still waiting for the
    // previous image to finish uploading.
    ++m_autoSendTicket;

    // A control that was just re-shown is still allocating a new composition
    // surface. DOM commands issued in that gap are dropped, so let it settle.
    constexpr int kReshowSettleMs = 400;
    if (m_reshownAt.isValid() && m_reshownAt.elapsed() < kReshowSettleMs) {
        const int wait = kReshowSettleMs - static_cast<int>(m_reshownAt.elapsed());
        AiLog::info(
          QStringLiteral("injectFile: waiting %1ms for the re-shown surface")
            .arg(wait));
        QTimer::singleShot(wait, this, [this, filePath, custom]() {
            activatePage();
            beginImageInjection(filePath, custom);
        });
        return;
    }
    beginImageInjection(filePath, custom);
}

void WebView2Host::beginImageInjection(const QString& filePath, bool custom)
{
    if (!m_webView) {
        return;
    }
    if (!m_injectFinished && m_chooserIntercepting) {
        enableFileChooserInterception(false, m_injectRun);
    }
    m_waitingForFileChooser = false;
    ++m_injectRun;
    ++m_injectTicket;
    m_injectFinished = false;
    m_injectCustom = custom;
    m_injectFilePath = filePath;
    m_imageStep = 0;
    m_imageJsPicked = false;
    m_fileChooserEventJson.clear();
    AiLog::info(QStringLiteral("injectFile: begin custom=%1")
                  .arg(custom ? QStringLiteral("true") : QStringLiteral("false")));
    runImageStep(m_injectRun);
}

void WebView2Host::advanceImageStep(quint64 run, const QString& reason)
{
    Q_UNUSED(reason)
    if (run != m_injectRun || m_injectFinished) {
        return;
    }
    AiLog::info(QStringLiteral("injectFile: advancing from step %1").arg(m_imageStep));
    ++m_imageStep;
    runImageStep(run);
}

void WebView2Host::runImageStep(quint64 run)
{
    if (!m_webView || run != m_injectRun || m_injectFinished) {
        return;
    }
    switch (m_imageStep) {
        case 0:
            startCdpInputLookup(run, m_injectCustom ? 2 : 10);
            return;
        case 1: {
            // JavaScript file input: assign a File via DataTransfer and dispatch
            // input/change. Works for hidden inputs in Shadow DOM and for sites
            // whose upload handler only reads input.files.
            if (!m_imageJsPicked) {
                evalJson(buildPickInputScript(), [this, run](const QString& raw) {
                    if (run != m_injectRun || m_injectFinished) {
                        return;
                    }
                    const QJsonObject obj =
                      QJsonDocument::fromJson(raw.toUtf8()).object();
                    if (!obj.value(QStringLiteral("ok")).toBool(false)) {
                        advanceImageStep(run, QStringLiteral("no file input for JS assignment"));
                        return;
                    }
                    m_imageJsPicked = true;
                    AiLog::info(QStringLiteral("injectFile: selected input"));
                    QTimer::singleShot(0, this, [this, run]() {
                        runImageStep(run);
                    });
                });
                return;
            }
            const QString base64 = imageBase64();
            if (base64.isEmpty()) {
                advanceImageStep(run, QStringLiteral("cannot read image file"));
                return;
            }
            evalJson(buildJsInputScript(base64), [this, run](const QString& raw) {
                if (run != m_injectRun || m_injectFinished) {
                    return;
                }
                const QJsonObject obj =
                  QJsonDocument::fromJson(raw.toUtf8()).object();
                if (obj.value(QStringLiteral("ok")).toBool(false)) {
                    finishImageSuccess(run,
                                       QStringLiteral("js-file-input"),
                                       compactJson(
                                         QJsonObject{ { QStringLiteral("method"),
                                                        QStringLiteral("js-file-input") } }));
                } else {
                    AiLog::debug(QStringLiteral("injectFile: file input failed"));
                    advanceImageStep(run, QStringLiteral("JS file input failed"));
                }
            });
            return;
        }
        case 2: {
            // Synthetic paste / drop of an image File into the best editor.
            const QString base64 = imageBase64();
            if (base64.isEmpty()) {
                advanceImageStep(run, QStringLiteral("cannot read image file"));
                return;
            }
            evalJson(buildPasteDropScript(base64), [this, run](const QString& raw) {
                if (run != m_injectRun || m_injectFinished) {
                    return;
                }
                const QJsonObject obj =
                  QJsonDocument::fromJson(raw.toUtf8()).object();
                if (obj.value(QStringLiteral("ok")).toBool(false)) {
                    AiLog::info(QStringLiteral(
                                  "injectFile: synthetic paste/drop accepted (paste=%1 drop=%2)")
                                  .arg(obj.value(QStringLiteral("paste")).toBool(false) ? "true" : "false")
                                  .arg(obj.value(QStringLiteral("drop")).toBool(false) ? "true" : "false"));
                    finishImageSuccess(run,
                                       QStringLiteral("synthetic-paste"),
                                       compactJson(
                                         QJsonObject{ { QStringLiteral("method"),
                                                        QStringLiteral("synthetic-paste") } }));
                } else {
                    advanceImageStep(run, QStringLiteral("synthetic paste/drop not handled"));
                }
            });
            return;
        }
        case 3: {
            // Put the image on the system clipboard and send a trusted Ctrl+V.
            QImage image;
            if (!image.load(m_injectFilePath)) {
                advanceImageStep(run, QStringLiteral("cannot decode image"));
                return;
            }
            auto backup = std::shared_ptr<QMimeData>(
              cloneMimeData(QApplication::clipboard()->mimeData()));
            QApplication::clipboard()->setImage(image);
            evalJson(buildFocusEditorScript(QString()),
                     [this, run, backup, image](const QString& raw) {
                         if (run != m_injectRun || m_injectFinished) {
                             restoreClipboardLater(this, backup, 0);
                             return;
                         }
                         const QJsonObject obj =
                           QJsonDocument::fromJson(raw.toUtf8()).object();
                         if (!obj.value(QStringLiteral("ok")).toBool(false)) {
                             restoreClipboardLater(this, backup, 0);
                             advanceImageStep(run, QStringLiteral("no editor for clipboard paste"));
                             return;
                         }
                         evalJson(QString::fromLatin1(kPasteWatchScript),
                                  [this, run, backup, image](const QString&) {
                                      if (run != m_injectRun || m_injectFinished) {
                                          restoreClipboardLater(this, backup, 0);
                                          return;
                                      }
                                      QTimer::singleShot(40, this, [this, run, backup, image]() {
                                          if (run != m_injectRun || m_injectFinished) {
                                              restoreClipboardLater(this, backup, 0);
                                              return;
                                          }
                                          dispatchCtrlKey('v', 86);
                                          QTimer::singleShot(420, this, [this, run, backup, image]() {
                                              if (run != m_injectRun || m_injectFinished) {
                                                  restoreClipboardLater(this, backup, 0);
                                                  return;
                                              }
                                              evalJson(QString::fromLatin1(kPasteCheckScript),
                                                       [this, run, backup](const QString& checkRaw) {
                                                           if (run != m_injectRun || m_injectFinished) {
                                                               restoreClipboardLater(this, backup, 0);
                                                               return;
                                                           }
                                                           const QJsonObject check =
                                                             QJsonDocument::fromJson(checkRaw.toUtf8()).object();
                                                           const bool changed =
                                                             check.value(QStringLiteral("changed")).toBool(false);
                                                           restoreClipboardLater(this, backup, 700);
                                                           if (changed) {
                                                               finishImageSuccess(
                                                                 run,
                                                                 QStringLiteral("clipboard-paste"),
                                                                 compactJson(QJsonObject{
                                                                   { QStringLiteral("method"),
                                                                     QStringLiteral("clipboard-paste") } }));
                                                           } else {
                                                               advanceImageStep(run, QStringLiteral("clipboard paste made no page change"));
                                                           }
                                                       });
                                          });
                                      });
                                  });
                     });
            return;
        }
        case 4: {
            // Last resort: click an upload/attachment control while CDP
            // intercepts the file chooser, then fill the chooser's node.
            enableFileChooserInterception(
              true, run, [this, run](bool interceptionOk) {
                  if (run != m_injectRun || m_injectFinished) {
                      return;
                  }
                  if (!interceptionOk) {
                      finishImageFailure(run, QStringLiteral("file chooser interception unavailable"));
                      return;
                  }
                  m_waitingForFileChooser = true;
                  m_fileChooserRun = run;
                  m_fileChooserEventJson.clear();
                  evalJson(buildClickUploadScript(),
                           [this, run](const QString& raw) {
                               if (run != m_injectRun || m_injectFinished) {
                                   return;
                               }
                               const QJsonObject obj =
                                 QJsonDocument::fromJson(raw.toUtf8()).object();
                               if (!obj.value(QStringLiteral("ok")).toBool(false)) {
                                   if (m_waitingForFileChooser) {
                                       m_waitingForFileChooser = false;
                                       enableFileChooserInterception(false, run);
                                       finishImageFailure(
                                         run,
                                         QStringLiteral("no upload control (%1)")
                                           .arg(obj.value(QStringLiteral("reason")).toString()));
                                   }
                                   return;
                               }
                               AiLog::info(QStringLiteral("injectFile: clicked upload control"));
                               QTimer::singleShot(1500, this, [this, run]() {
                                   if (run != m_injectRun || m_injectFinished ||
                                       !m_waitingForFileChooser ||
                                       m_fileChooserRun != run) {
                                       return;
                                   }
                                   m_waitingForFileChooser = false;
                                   enableFileChooserInterception(false, run);
                                   AiLog::warn(QStringLiteral(
                                     "injectFile: upload control opened no file chooser"));
                                   // Dismiss any menu the click opened.
                                   auto sendKey = [this](const QString& type) {
                                       if (!m_webView) {
                                           return;
                                       }
                                       QJsonObject params{
                                           { QStringLiteral("type"), type },
                                           { QStringLiteral("key"), QStringLiteral("Escape") },
                                           { QStringLiteral("code"), QStringLiteral("Escape") },
                                           { QStringLiteral("windowsVirtualKeyCode"), 27 },
                                           { QStringLiteral("nativeVirtualKeyCode"), 27 }
                                       };
                                       m_webView->CallDevToolsProtocolMethod(
                                         L"Input.dispatchKeyEvent",
                                         compactJson(params).toStdWString().c_str(),
                                         nullptr);
                                   };
                                   sendKey(QStringLiteral("keyDown"));
                                   sendKey(QStringLiteral("keyUp"));
                                   // Maybe the click created a file input without
                                   // opening the chooser; try JS assignment once.
                                   QTimer::singleShot(150, this, [this, run]() {
                                       if (run != m_injectRun || m_injectFinished) {
                                           return;
                                       }
                                       evalJson(buildPickInputScript(),
                                                [this, run](const QString& pickRaw) {
                                                    if (run != m_injectRun || m_injectFinished) {
                                                        return;
                                                    }
                                                    const QJsonObject pick =
                                                      QJsonDocument::fromJson(pickRaw.toUtf8()).object();
                                                    if (!pick.value(QStringLiteral("ok")).toBool(false)) {
                                                        finishImageFailure(run, QStringLiteral("no file input or upload control"));
                                                        return;
                                                    }
                                                    m_imageJsPicked = true;
                                                    const QString base64 = imageBase64();
                                                    if (base64.isEmpty()) {
                                                        finishImageFailure(run, QStringLiteral("cannot read image file"));
                                                        return;
                                                    }
                                                    evalJson(buildJsInputScript(base64),
                                                             [this, run](const QString& jsRaw) {
                                                                 if (run != m_injectRun || m_injectFinished) {
                                                                     return;
                                                                 }
                                                                 const QJsonObject js =
                                                                   QJsonDocument::fromJson(jsRaw.toUtf8()).object();
                                                                 if (js.value(QStringLiteral("ok")).toBool(false)) {
                                                                     finishImageSuccess(
                                                                       run,
                                                                       QStringLiteral("click-upload-js-input"),
                                                                       compactJson(QJsonObject{
                                                                         { QStringLiteral("method"),
                                                                           QStringLiteral("click-upload-js-input") } }));
                                                                 } else {
                                                                     finishImageFailure(run, QStringLiteral("all methods failed"));
                                                                 }
                                                             });
                                                });
                                   });
                               });
                           },
                           true);
              });
            return;
        }
        default:
            finishImageFailure(run, QStringLiteral("no method accepted the image"));
            return;
    }
}

void WebView2Host::startCdpInputLookup(quint64 run, int retriesLeft)
{
    if (!m_webView || run != m_injectRun || m_injectFinished) {
        return;
    }
    if (retriesLeft <= 0) {
        AiLog::info(QStringLiteral("injectFile: file input not found, trying fallbacks"));
        advanceImageStep(run, QStringLiteral("input not found"));
        return;
    }
    const quint64 ticket = ++m_injectTicket;

    if (m_injectCustom) {
        // Custom page: let JS rank every file input (avatar/profile inputs are
        // common on third-party sites) and mark the composer one, then use the
        // trusted CDP path on that node.
        evalJson(buildPickInputScript(), [this, run, retriesLeft](const QString& raw) {
            if (!m_webView || run != m_injectRun || m_injectFinished) {
                return;
            }
            const QJsonObject obj = QJsonDocument::fromJson(raw.toUtf8()).object();
            if (!obj.value(QStringLiteral("ok")).toBool(false)) {
                if (retriesLeft > 1) {
                    QTimer::singleShot(300, this, [this, run, retriesLeft]() {
                        if (run == m_injectRun && !m_injectFinished) {
                            startCdpInputLookup(run, retriesLeft - 1);
                        }
                    });
                } else {
                    advanceImageStep(run, QStringLiteral("no file input found"));
                }
                return;
            }
            m_imageJsPicked = true;
            AiLog::info(QStringLiteral("injectFile: selected input"));
            queryPickedInputNode(run, QString());
        });
        return;
    }

    // Built-in pages: keep the original DOM.getDocument(pierce) +
    // querySelector('input[type=file]') flow and retry cadence.
    QTimer::singleShot(1200, this, [this, run, retriesLeft, ticket]() {
        if (ticket != m_injectTicket || run != m_injectRun || m_injectFinished) {
            return;
        }
        AiLog::warn(QStringLiteral("injectFile: lookup timed out (retries left=%1), re-activating page")
                      .arg(retriesLeft - 1));
        activatePage();
        startCdpInputLookup(run, retriesLeft - 1);
    });
    auto docCallback =
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
        [this, run, retriesLeft, ticket](HRESULT result,
                                         LPCWSTR returnObjectAsJson) -> HRESULT {
            if (ticket != m_injectTicket || run != m_injectRun || m_injectFinished) {
                return S_OK;
            }
            if (FAILED(result) || !returnObjectAsJson) {
                AiLog::warn(QStringLiteral("injectFile getDocument failed"));
                ++m_injectTicket;
                QTimer::singleShot(300, this, [this, run, retriesLeft]() {
                    if (run == m_injectRun && !m_injectFinished) {
                        startCdpInputLookup(run, retriesLeft - 1);
                    }
                });
                return result;
            }
            const QJsonDocument doc = QJsonDocument::fromJson(
              QString::fromWCharArray(returnObjectAsJson).toUtf8());
            const int nodeId = doc.object()
                                 .value(QStringLiteral("root"))
                                 .toObject()
                                 .value(QStringLiteral("nodeId"))
                                 .toInt(-1);
            if (nodeId < 0) {
                AiLog::warn(QStringLiteral("injectFile: bad root nodeId"));
                ++m_injectTicket;
                QTimer::singleShot(300, this, [this, run, retriesLeft]() {
                    if (run == m_injectRun && !m_injectFinished) {
                        startCdpInputLookup(run, retriesLeft - 1);
                    }
                });
                return S_OK;
            }
            const QJsonObject query = {
                { QStringLiteral("nodeId"), nodeId },
                { QStringLiteral("pierce"), true },
                { QStringLiteral("selector"), QStringLiteral("input[type=file]") }
            };
            auto queryCallback =
              Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
                [this, run, retriesLeft, ticket](HRESULT r2,
                                                  LPCWSTR queryResult) -> HRESULT {
                    if (ticket != m_injectTicket || run != m_injectRun || m_injectFinished) {
                        return S_OK;
                    }
                    if (FAILED(r2) || !queryResult) {
                        AiLog::warn(QStringLiteral("injectFile querySelector failed"));
                        ++m_injectTicket;
                        QTimer::singleShot(300, this, [this, run, retriesLeft]() {
                            if (run == m_injectRun && !m_injectFinished) {
                                startCdpInputLookup(run, retriesLeft - 1);
                            }
                        });
                        return r2;
                    }
                    const QJsonDocument qd = QJsonDocument::fromJson(
                      QString::fromWCharArray(queryResult).toUtf8());
                    const int inputNodeId =
                      qd.object().value(QStringLiteral("nodeId")).toInt(-1);
                    if (inputNodeId <= 0) {
                        AiLog::debug(QStringLiteral(
                                       "injectFile: input not ready (nodeId=%1), retries left=%2")
                                       .arg(inputNodeId)
                                       .arg(retriesLeft - 1));
                        ++m_injectTicket;
                        QTimer::singleShot(500, this, [this, run, retriesLeft]() {
                            if (run == m_injectRun && !m_injectFinished) {
                                startCdpInputLookup(run, retriesLeft - 1);
                            }
                        });
                        return S_OK;
                    }
                    AiLog::info(QStringLiteral("injectFile: input nodeId=%1")
                                  .arg(inputNodeId));
                    ++m_injectTicket;
                    QJsonObject params{
                        { QStringLiteral("nodeId"), inputNodeId },
                        { QStringLiteral("files"),
                          QJsonArray{ nativePathForCdp(m_injectFilePath) } }
                    };
                    sendSetFileInputFiles(compactJson(params),
                                          run,
                                          QStringLiteral("file-input"));
                    return S_OK;
                });
            m_webView->CallDevToolsProtocolMethod(
              L"DOM.querySelector",
              compactJson(query).toStdWString().c_str(),
              queryCallback.Get());
            return S_OK;
        });
    m_webView->CallDevToolsProtocolMethod(
      L"DOM.getDocument", L"{\"pierce\":true}", docCallback.Get());
}

void WebView2Host::queryPickedInputNode(quint64 run, const QString&)
{
    if (!m_webView || run != m_injectRun || m_injectFinished) {
        return;
    }
    const quint64 ticket = ++m_injectTicket;
    QTimer::singleShot(1500, this, [this, run, ticket]() {
        if (ticket != m_injectTicket || run != m_injectRun || m_injectFinished) {
            return;
        }
        AiLog::warn(QStringLiteral("injectFile: picked input CDP lookup timed out"));
        advanceImageStep(run, QStringLiteral("picked input lookup timeout"));
    });
    auto docCallback =
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
        [this, run, ticket](HRESULT result, LPCWSTR raw) -> HRESULT {
            if (ticket != m_injectTicket || run != m_injectRun || m_injectFinished) {
                return S_OK;
            }
            if (FAILED(result) || !raw) {
                ++m_injectTicket;
                advanceImageStep(run, QStringLiteral("picked input getDocument failed"));
                return result;
            }
            const QJsonDocument doc = QJsonDocument::fromJson(
              QString::fromWCharArray(raw).toUtf8());
            const int rootId = doc.object()
                                 .value(QStringLiteral("root"))
                                 .toObject()
                                 .value(QStringLiteral("nodeId"))
                                 .toInt(-1);
            if (rootId < 0) {
                ++m_injectTicket;
                advanceImageStep(run, QStringLiteral("picked input bad root"));
                return S_OK;
            }
            const QJsonObject query = {
                { QStringLiteral("nodeId"), rootId },
                { QStringLiteral("pierce"), true },
                { QStringLiteral("selector"),
                  QStringLiteral("[data-aishot-file-pick=\"1\"]") }
            };
            auto queryCallback =
              Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
                [this, run, ticket](HRESULT r2, LPCWSTR qraw) -> HRESULT {
                    if (ticket != m_injectTicket || run != m_injectRun || m_injectFinished) {
                        return S_OK;
                    }
                    int nodeId = -1;
                    if (SUCCEEDED(r2) && qraw) {
                        const QJsonDocument qd = QJsonDocument::fromJson(
                          QString::fromWCharArray(qraw).toUtf8());
                        nodeId = qd.object().value(QStringLiteral("nodeId")).toInt(-1);
                    }
                    if (nodeId <= 0) {
                        // Shadow DOM node the CDP query cannot see: step 1
                        // assigns the file through JS on the already-picked
                        // element instead.
                        AiLog::debug(QStringLiteral(
                          "injectFile: picked input not reachable by CDP, using JS assignment"));
                        ++m_injectTicket;
                        advanceImageStep(run, QStringLiteral("picked input not in CDP tree"));
                        return S_OK;
                    }
                    AiLog::info(QStringLiteral("injectFile: picked input nodeId=%1")
                                  .arg(nodeId));
                    ++m_injectTicket;
                    QJsonObject params{
                        { QStringLiteral("nodeId"), nodeId },
                        { QStringLiteral("files"),
                          QJsonArray{ nativePathForCdp(m_injectFilePath) } }
                    };
                    sendSetFileInputFiles(compactJson(params),
                                          run,
                                          QStringLiteral("file-input"));
                    return S_OK;
                });
            m_webView->CallDevToolsProtocolMethod(
              L"DOM.querySelector",
              compactJson(query).toStdWString().c_str(),
              queryCallback.Get());
            return S_OK;
        });
    m_webView->CallDevToolsProtocolMethod(
      L"DOM.getDocument", L"{\"pierce\":true}", docCallback.Get());
}

void WebView2Host::sendSetFileInputFiles(const QString& paramsJson,
                                         quint64 run,
                                         const QString& via)
{
    if (!m_webView || run != m_injectRun || m_injectFinished) {
        return;
    }
    const quint64 ticket = ++m_injectTicket;
    QTimer::singleShot(3000, this, [this, run, ticket, via]() {
        if (ticket != m_injectTicket || run != m_injectRun || m_injectFinished) {
            return;
        }
        AiLog::warn(QStringLiteral("injectFile: %1 setFileInputFiles timed out").arg(via));
        advanceImageStep(run, QStringLiteral("%1 timeout").arg(via));
    });
    auto done =
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
        [this, run, ticket, via](HRESULT result,
                                 LPCWSTR returnObjectAsJson) -> HRESULT {
            if (ticket != m_injectTicket || run != m_injectRun || m_injectFinished) {
                return S_OK;
            }
            ++m_injectTicket; // cancel the timeout above
            bool ok = SUCCEEDED(result);
            QString raw = returnObjectAsJson
                            ? QString::fromWCharArray(returnObjectAsJson)
                            : QStringLiteral("{}");
            const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
            if (ok && doc.isObject()) {
                const QJsonObject obj = doc.object();
                if (obj.contains(QStringLiteral("error")) ||
                    obj.value(QStringLiteral("code")).isDouble()) {
                    ok = false;
                }
            } else if (ok && !doc.isObject() && !raw.trimmed().isEmpty() &&
                       raw.trimmed() != QStringLiteral("null")) {
                // A non-object reply that is not {} is usually a CDP error.
                if (raw.contains(QStringLiteral("error"))) {
                    ok = false;
                }
            }
            if (ok) {
                finishImageSuccess(run, via, raw.trimmed().isEmpty() ? QStringLiteral("{}") : raw);
            } else {
                AiLog::warn(QStringLiteral("injectFile: %1 setFileInputFiles failed").arg(via));
                advanceImageStep(run, QStringLiteral("%1 setFileInputFiles failed").arg(via));
            }
            return S_OK;
        });
    m_webView->CallDevToolsProtocolMethod(
      L"DOM.setFileInputFiles", paramsJson.toStdWString().c_str(), done.Get());
}

QString WebView2Host::imageBase64() const
{
    QFile file(m_injectFilePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    return QString::fromLatin1(file.readAll().toBase64());
}

void WebView2Host::enableFileChooserInterception(
  bool enabled,
  quint64 run,
  const std::function<void(bool)>& done)
{
    Q_UNUSED(run)
    if (!m_webView) {
        if (enabled) {
            m_chooserIntercepting = false;
        }
        if (done) {
            done(false);
        }
        return;
    }
    const QJsonObject params{ { QStringLiteral("enabled"), enabled } };
    const QString json = compactJson(params);
    auto afterSet =
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
        [this, enabled, done](HRESULT result, LPCWSTR raw) -> HRESULT {
            bool ok = SUCCEEDED(result);
            if (ok && raw != nullptr) {
                const QString text = QString::fromWCharArray(raw).trimmed();
                if (text.contains(QStringLiteral("error")) ||
                    text.contains(QStringLiteral("\"code\""))) {
                    ok = false;
                }
            }
            if (!enabled || !ok) {
                m_chooserIntercepting = false;
            } else {
                m_chooserIntercepting = true;
            }
            if (enabled) {
                if (done) {
                    done(ok);
                }
            }
            return S_OK;
        });
    if (enabled) {
        // Page events (fileChooserOpened) are delivered only while the Page
        // domain is enabled.
        m_webView->CallDevToolsProtocolMethod(L"Page.enable", L"{}", nullptr);
    }
    m_webView->CallDevToolsProtocolMethod(
      L"Page.setInterceptFileChooserDialog",
      json.toStdWString().c_str(),
      afterSet.Get());
}

void WebView2Host::handleFileChooserEvent()
{
    if (!m_waitingForFileChooser) {
        return;
    }
    const quint64 run = m_fileChooserRun;
    m_waitingForFileChooser = false;
    enableFileChooserInterception(false, run);
    if (!m_webView || run != m_injectRun || m_injectFinished) {
        return;
    }
    const QJsonObject obj =
      QJsonDocument::fromJson(m_fileChooserEventJson.toUtf8()).object();
    const int backendNodeId =
      obj.value(QStringLiteral("backendNodeId")).toInt(-1);
    if (backendNodeId <= 0) {
        AiLog::warn(QStringLiteral("injectFile: file chooser event had no backendNodeId"));
        finishImageFailure(run, QStringLiteral("file chooser event unusable"));
        return;
    }
    AiLog::info(QStringLiteral("injectFile: file chooser intercepted backendNodeId=%1")
                  .arg(backendNodeId));
    QJsonObject params{
        { QStringLiteral("files"),
          QJsonArray{ nativePathForCdp(m_injectFilePath) } },
        { QStringLiteral("backendNodeId"), backendNodeId }
    };
    sendSetFileInputFiles(compactJson(params),
                          run,
                          QStringLiteral("file-chooser-input"));
}

void WebView2Host::finishImageSuccess(quint64 run,
                                      const QString& method,
                                      const QString& resultJson)
{
    if (run != m_injectRun || m_injectFinished) {
        return;
    }
    m_injectFinished = true;
    ++m_injectTicket;
    m_waitingForFileChooser = false;
    if (m_chooserIntercepting) {
        enableFileChooserInterception(false, run);
    }
    AiLog::info(QStringLiteral("injectFile: succeeded via %1").arg(method));
    const QString json = resultJson.trimmed().isEmpty()
                           ? compactJson(QJsonObject{ { QStringLiteral("method"),
                                                        method } })
                           : resultJson;
    emit fileInjected(json);
}

void WebView2Host::finishImageFailure(quint64 run, const QString& reason)
{
    if (run != m_injectRun || m_injectFinished) {
        return;
    }
    m_injectFinished = true;
    ++m_injectTicket;
    m_waitingForFileChooser = false;
    if (m_chooserIntercepting) {
        enableFileChooserInterception(false, run);
    }
    AiLog::warn(QStringLiteral("injectFile: all methods failed"));
    emit fileInjected(compactJson(
      QJsonObject{ { QStringLiteral("error"),
                     QStringLiteral("inject failed: %1").arg(reason) } }));
}

namespace {

// Reports whether the page is ready for the screenshot to be sent: a visible
// Send control, no upload progress left, and the attachment already in the
// composer. Kept as one script so a poll costs a single CDP round trip.
// Deliberately selector-light: Doubao and DeepSeek put the control in wildly
// different markup, so this matches on data-testid / aria-label / class
// fragments, then falls back to any visible submit button.
const char* const kSendProbeScript = R"JS(
(function(){try{
  function box(el){var r=el.getBoundingClientRect();
    return (r.width>6&&r.height>6)?{x:Math.round(r.left+r.width/2),y:Math.round(r.top+r.height/2)}:null;}
  function off(el){
    if(!el)return true;
    if(el.disabled)return true;
    if((el.getAttribute('aria-disabled')||'')==='true')return true;
    var c=(typeof el.className==='string'?el.className:'');
    return /button-disabled|icon-button--disabled|\bis-disabled\b/i.test(c);}
  function anyVisible(sel){var e=document.querySelectorAll(sel);
    for(var i=0;i<e.length;i++){if(box(e[i]))return true;}return false;}
  var att=anyVisible('img[src^="blob:"],[class*="attachment"],[class*="upload-item"],[class*="file-item"],[data-testid*="attachment"]');
  var busy=anyVisible('[role="progressbar"],mat-progress-bar,[class*="upload-progress"],[class*="uploading"]');
  var sels=['[data-testid*="send"]','[aria-label*="发送"]','[aria-label*="Send"]',
            '[class*="send-btn"]','[class*="send-button"]','[class*="sendBtn"]',
            '[class*="send_btn"]','button[type="submit"]'];
  var btn=null;
  for(var s=0;s<sels.length&&!btn;s++){
    var els=document.querySelectorAll(sels[s]);
    for(var k=els.length-1;k>=0;k--){if(box(els[k])){btn=els[k];break;}}
  }
  var p=btn?box(btn):null;
  return JSON.stringify({x:p?p.x:-1,y:p?p.y:-1,dis:btn?off(btn):true,
                         busy:busy,att:att,
                         ed:anyVisible('[contenteditable="true"],textarea')});
}catch(e){return JSON.stringify({x:-1,y:-1,dis:true,busy:false,att:false,ed:false});}})()
)JS";

const char* const kFocusEditorScript = R"JS(
(function(){try{
  var e=document.querySelector('[contenteditable="true"],textarea');
  if(!e)return 'no-editor';
  e.focus();
  return 'focused';
}catch(x){return 'err';}})()
)JS";

} // namespace

void WebView2Host::evalJson(
  const QString& script,
  const std::function<void(const QString&)>& done,
  bool userGesture)
{
    if (!m_webView) {
        return;
    }
    QJsonObject params = {
        { QStringLiteral("expression"), script },
        { QStringLiteral("returnByValue"), true }
    };
    if (userGesture) {
        params.insert(QStringLiteral("userGesture"), true);
    }
    const QString json = compactJson(params);
    auto handler =
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
        [done](HRESULT result, LPCWSTR raw) -> HRESULT {
            if (FAILED(result) || raw == nullptr) {
                return S_OK;
            }
            const QJsonDocument doc = QJsonDocument::fromJson(
              QString::fromWCharArray(raw).toUtf8());
            const QJsonValue value = doc.object()
                                       .value(QStringLiteral("result"))
                                       .toObject()
                                       .value(QStringLiteral("value"));
            // Every probe returns a JSON string; anything else (undefined,
            // an exception object) is reported as empty so callers just retry.
            done(value.isString() ? value.toString() : QString());
            return S_OK;
        });
    m_webView->CallDevToolsProtocolMethod(
      L"Runtime.evaluate", json.toStdWString().c_str(), handler.Get());
}

void WebView2Host::clickPoint(int x, int y)
{
    if (!m_webView) {
        return;
    }
    const auto send = [this, x, y](const char* type, int buttons, int count) {
        const QJsonObject params = {
            { QStringLiteral("type"), QString::fromLatin1(type) },
            { QStringLiteral("x"), x },
            { QStringLiteral("y"), y },
            { QStringLiteral("button"), QStringLiteral("left") },
            { QStringLiteral("buttons"), buttons },
            { QStringLiteral("clickCount"), count }
        };
        const QString json = QString::fromUtf8(
          QJsonDocument(params).toJson(QJsonDocument::Compact));
        return m_webView->CallDevToolsProtocolMethod(
          L"Input.dispatchMouseEvent", json.toStdWString().c_str(), nullptr);
    };
    send("mouseMoved", 0, 0);
    const HRESULT pressed = send("mousePressed", 1, 1);
    const auto ticket = m_autoSendTicket;
    // Press and release in separate turns: frameworks that arm their click
    // handler on the release need the two events to be in different tasks.
    QTimer::singleShot(50, this, [this, x, y, ticket, pressed]() {
        if (!m_webView) {
            return;
        }
        const QJsonObject params = {
            { QStringLiteral("type"), QStringLiteral("mouseReleased") },
            { QStringLiteral("x"), x },
            { QStringLiteral("y"), y },
            { QStringLiteral("button"), QStringLiteral("left") },
            { QStringLiteral("buttons"), 0 },
            { QStringLiteral("clickCount"), 1 }
        };
        const QString json = QString::fromUtf8(
          QJsonDocument(params).toJson(QJsonDocument::Compact));
        const HRESULT released = m_webView->CallDevToolsProtocolMethod(
          L"Input.dispatchMouseEvent", json.toStdWString().c_str(), nullptr);
        if (ticket == m_autoSendTicket) {
            emit autoSendFinished(SUCCEEDED(pressed) && SUCCEEDED(released));
        }
    });
}

void WebView2Host::insertPrompt(const QString& text)
{
    if (text.isEmpty() || !isAllowedInjectionTarget()) {
        emit promptInserted(false);
        return;
    }
    const quint64 ticket = ++m_promptTicket;
    AiLog::info(QStringLiteral("insertPrompt: trying input methods (%1 chars)")
                  .arg(text.size()));
    focusEditorForPrompt(text, ticket, 0);
}

void WebView2Host::focusEditorForPrompt(const QString& text,
                                        quint64 ticket,
                                        int nextAttempt)
{
    if (!m_webView || ticket != m_promptTicket) {
        return;
    }
    evalJson(buildFocusEditorScript(text),
             [this, text, ticket, nextAttempt](const QString& raw) {
                 if (!m_webView || ticket != m_promptTicket) {
                     return;
                 }
                 const QJsonObject obj =
                   QJsonDocument::fromJson(raw.toUtf8()).object();
                 if (!obj.value(QStringLiteral("ok")).toBool(false)) {
                     AiLog::debug(QStringLiteral(
                                    "insertPrompt: no editor before method %1")
                                    .arg(nextAttempt));
                     // A login form or a slow page must not receive blind
                     // keystrokes. Retry discovery within the existing budget.
                     QTimer::singleShot(250, this, [this, text, ticket, nextAttempt] {
                         focusEditorForPrompt(text, ticket, nextAttempt);
                     });
                     return;
                 }
                 if (obj.value(QStringLiteral("alreadyPresent")).toBool()) {
                     finishPromptAttempt(text, true, QStringLiteral("already-present"));
                     return;
                 }
                 runPromptAttempt(nextAttempt, text, ticket);
             });
}

void WebView2Host::runPromptAttempt(int attempt,
                                    const QString& text,
                                    quint64 ticket)
{
    if (!m_webView || ticket != m_promptTicket) {
        return;
    }
    if (attempt > 4) {
        finishPromptAttempt(text, false, QStringLiteral("all-methods-failed"));
        return;
    }
    switch (attempt) {
        case 0: {
            // Trusted input insertion via CDP (the original method).
            const QJsonObject params{ { QStringLiteral("text"), text } };
            auto done =
              Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
                [this, text, ticket](HRESULT, LPCWSTR) -> HRESULT {
                    if (!m_webView || ticket != m_promptTicket) {
                        return S_OK;
                    }
                    QTimer::singleShot(160, this, [this, text, ticket]() {
                        verifyPromptAttempt(0, text, ticket);
                    });
                    return S_OK;
                });
            m_webView->CallDevToolsProtocolMethod(
              L"Input.insertText",
              compactJson(params).toStdWString().c_str(),
              done.Get());
            return;
        }
        case 1:
            evalJson(buildPromptExecScript(text),
                     [this, text, ticket](const QString&) {
                         if (!m_webView || ticket != m_promptTicket) {
                             return;
                         }
                         QTimer::singleShot(130, this, [this, text, ticket]() {
                             verifyPromptAttempt(1, text, ticket);
                         });
                     });
            return;
        case 2:
            evalJson(buildPromptValueScript(text),
                     [this, text, ticket](const QString&) {
                         if (!m_webView || ticket != m_promptTicket) {
                             return;
                         }
                         QTimer::singleShot(130, this, [this, text, ticket]() {
                             verifyPromptAttempt(2, text, ticket);
                         });
                     });
            return;
        case 3:
            evalJson(buildPromptPasteScript(text),
                     [this, text, ticket](const QString&) {
                         if (!m_webView || ticket != m_promptTicket) {
                             return;
                         }
                         QTimer::singleShot(160, this, [this, text, ticket]() {
                             verifyPromptAttempt(3, text, ticket);
                         });
                     });
            return;
        case 4: {
            // Last resort: system clipboard text + trusted Ctrl+V.
            evalJson(buildFocusEditorScript(text),
                     [this, text, ticket](const QString& raw) {
                         if (!m_webView || ticket != m_promptTicket) {
                             return;
                         }
                         const QJsonObject obj =
                           QJsonDocument::fromJson(raw.toUtf8()).object();
                         if (!obj.value(QStringLiteral("ok")).toBool(false)) {
                             finishPromptAttempt(text, false,
                                                 QStringLiteral("clipboard-no-editor"));
                             return;
                         }
                         QClipboard* clipboard = QApplication::clipboard();
                         auto backup = std::shared_ptr<QMimeData>(
                           cloneMimeData(clipboard->mimeData()));
                         clipboard->setText(text);
                         QTimer::singleShot(60, this, [this, text, ticket, backup]() {
                             if (!m_webView || ticket != m_promptTicket) {
                                 restoreClipboardLater(this, backup, 0);
                                 return;
                             }
                             dispatchCtrlKey('v', 86);
                             QTimer::singleShot(280, this, [this, text, ticket, backup]() {
                                 restoreClipboardLater(this, backup, 900);
                                 if (!m_webView || ticket != m_promptTicket) {
                                     return;
                                 }
                                 verifyPromptAttempt(4, text, ticket);
                             });
                         });
                     });
            return;
        }
        default:
            return;
    }
}

void WebView2Host::verifyPromptAttempt(int attempt,
                                       const QString& text,
                                       quint64 ticket)
{
    if (!m_webView || ticket != m_promptTicket) {
        return;
    }
    evalJson(QString::fromLatin1(kVerifyPromptScript),
             [this, attempt, text, ticket](const QString& raw) {
                 if (!m_webView || ticket != m_promptTicket) {
                     return;
                 }
                 const QJsonObject obj =
                   QJsonDocument::fromJson(raw.toUtf8()).object();
                 static const char* const kMethods[] = {
                     "input-insert-text",
                     "exec-command",
                     "value-setter",
                     "synthetic-paste-text",
                     "clipboard-ctrl-v",
                 };
                 if (obj.value(QStringLiteral("ok")).toBool(false)) {
                     finishPromptAttempt(text, true,
                                         QString::fromLatin1(kMethods[attempt]));
                     return;
                 }
                 if (attempt >= 4) {
                     finishPromptAttempt(text, false,
                                         QStringLiteral("all-methods-failed"));
                     return;
                 }
                 AiLog::debug(QStringLiteral("insertPrompt: method %1 not verified").arg(attempt));
                 QTimer::singleShot(60, this, [this, attempt, text, ticket]() {
                     runPromptAttempt(attempt + 1, text, ticket);
                 });
             });
}

void WebView2Host::finishPromptAttempt(const QString& text,
                                       bool ok,
                                       const QString& method)
{
    ++m_promptTicket; // latch: late callbacks from this run become no-ops
    if (ok) {
        AiLog::info(QStringLiteral("insertPrompt: succeeded via %1 (%2 chars)")
                      .arg(method)
                      .arg(text.size()));
    } else {
        AiLog::warn(QStringLiteral("insertPrompt: all methods failed (%1)")
                      .arg(method));
    }
    emit promptInserted(ok);
}

void WebView2Host::dispatchCtrlKey(char key, int virtualKey)
{
    if (!m_webView) {
        return;
    }
    const QString keyText = QString(QChar(key));
    const QString code = key == 'v'   ? QStringLiteral("KeyV")
                         : key == 'c' ? QStringLiteral("KeyC")
                                      : QStringLiteral("KeyA");
    auto send = [this, keyText, code, virtualKey](const QString& type) {
        if (!m_webView) {
            return;
        }
        QJsonObject params{
            { QStringLiteral("type"), type },
            { QStringLiteral("modifiers"), 2 }, // Ctrl
            { QStringLiteral("key"), keyText },
            { QStringLiteral("code"), code },
            { QStringLiteral("windowsVirtualKeyCode"), virtualKey },
            { QStringLiteral("nativeVirtualKeyCode"), virtualKey }
        };
        m_webView->CallDevToolsProtocolMethod(
          L"Input.dispatchKeyEvent",
          compactJson(params).toStdWString().c_str(),
          nullptr);
    };
    send(QStringLiteral("keyDown"));
    QTimer::singleShot(40, this, [send]() { send(QStringLiteral("keyUp")); });
}

void WebView2Host::cancelComposition()
{
    ++m_promptTicket;
    ++m_autoSendTicket;
}

void WebView2Host::autoSend()
{
    if (!isAllowedInjectionTarget()) {
        emit autoSendFinished(false);
        return;
    }
    const quint64 ticket = ++m_autoSendTicket;

    AiLog::info(QStringLiteral(
      "autoSend: waiting for the attachment to settle"));

    // 24 x 500 ms = 12 s. The thumbnail appears immediately but both sites keep
    // Send disabled until their upload finishes, and a cold page can take a
    // couple of seconds longer than the visible progress bar suggests.
    constexpr int kPolls = 24;
    auto step = std::make_shared<std::function<void(int)>>();
    // Only pending callbacks keep the next poll alive.
    std::weak_ptr<std::function<void(int)>> weak = step;
    *step = [this, ticket, weak](int left) {
        const auto self = weak.lock();
        if (!self || !m_webView || ticket != m_autoSendTicket) {
            return;
        }
        if (left <= 0) {
            AiLog::warn(QStringLiteral(
              "autoSend: gave up, the send control never became ready"));
            emit autoSendFinished(false);
            return;
        }
        evalJson(kSendProbeScript,
                 [this, ticket, left, self](const QString& raw) {
                     if (!m_webView || ticket != m_autoSendTicket) {
                         return;
                     }
                     const QJsonObject state =
                       QJsonDocument::fromJson(raw.toUtf8()).object();
                     const int x = state.value(QStringLiteral("x")).toInt(-1);
                     const int y = state.value(QStringLiteral("y")).toInt(-1);
                     const bool disabled =
                       state.value(QStringLiteral("dis")).toBool(true);
                     const bool busy =
                       state.value(QStringLiteral("busy")).toBool(false);
                     const bool attached =
                       state.value(QStringLiteral("att")).toBool(false);
                     const bool haveEditor =
                       state.value(QStringLiteral("ed")).toBool(false);
                     // The prompt text alone already enables Send, so an
                     // enabled button is not proof that the image finished
                     // uploading. Wait for the attachment (4 s escape hatch in
                     // case this site's thumbnail does not match the probe).
                     const bool settled = attached || left <= kPolls - 8;
                     if (x >= 0 && y >= 0 && !disabled && !busy && settled) {
                         AiLog::info(QStringLiteral(
                                       "autoSend: clicking send at %1,%2")
                                       .arg(x)
                                       .arg(y));
                         clickPoint(x, y);
                         return;
                     }
                     // Pages without a recognisable Send control still submit
                     // on Enter. Only do this once the image is really in the
                     // composer, never on a half-uploaded one.
                     if (x < 0 && haveEditor && attached && !busy &&
                         left <= kPolls - 8) {
                         AiLog::info(QStringLiteral(
                           "autoSend: no send control, pressing Enter"));
                         evalJson(
                           QString::fromLatin1(kFocusEditorScript),
                           [this, ticket](const QString& focusResult) {
                               if (!m_webView || ticket != m_autoSendTicket) {
                                   return;
                               }
                               if (focusResult != QStringLiteral("focused")) {
                                   emit autoSendFinished(false);
                                   return;
                               }
                               const QJsonObject down = {
                                   { QStringLiteral("type"),
                                     QStringLiteral("keyDown") },
                                   { QStringLiteral("key"),
                                     QStringLiteral("Enter") },
                                   { QStringLiteral("code"),
                                     QStringLiteral("Enter") },
                                   { QStringLiteral("windowsVirtualKeyCode"), 13 },
                                   { QStringLiteral("nativeVirtualKeyCode"), 13 },
                                   { QStringLiteral("text"), QStringLiteral("\r") }
                               };
                               const QString json = QString::fromUtf8(
                                 QJsonDocument(down).toJson(
                                   QJsonDocument::Compact));
                               const HRESULT pressed = m_webView->CallDevToolsProtocolMethod(
                                 L"Input.dispatchKeyEvent",
                                 json.toStdWString().c_str(),
                                 nullptr);
                               QJsonObject up = down;
                               up[QStringLiteral("type")] =
                                 QStringLiteral("keyUp");
                               up.remove(QStringLiteral("text"));
                               const HRESULT released = m_webView->CallDevToolsProtocolMethod(
                                 L"Input.dispatchKeyEvent",
                                 QString::fromUtf8(
                                   QJsonDocument(up).toJson(
                                     QJsonDocument::Compact))
                                   .toStdWString()
                                   .c_str(),
                                 nullptr);
                               emit autoSendFinished(SUCCEEDED(pressed) && SUCCEEDED(released));
                           });
                         return;
                     }
                     QTimer::singleShot(500, this, [self, left]() {
                         (*self)(left - 1);
                     });
                 });
    };
    (*step)(kPolls);
}

void WebView2Host::syncRasterScale(qreal scale)
{
    if (scale <= 0.0) {
        return;
    }
    if (m_rasterScale > 0.0 && qFuzzyCompare(scale, m_rasterScale)) {
        return;
    }
    m_rasterScale = scale;
    // The widget DPR is logged next to it on purpose: when they differ, the
    // window is in the middle of a monitor change and any bounds computed from
    // the widget value would have been wrong.
    AiLog::info(QStringLiteral("raster scale %1 (widget dpr %2) size=%3x%4 [%5]")
                  .arg(scale, 0, 'f', 3)
                  .arg(devicePixelRatioF(), 0, 'f', 3)
                  .arg(width())
                  .arg(height())
                  .arg(m_userDataFolder.section(QLatin1Char('/'), -1)));
    Microsoft::WRL::ComPtr<ICoreWebView2Controller3> controller3;
    if (SUCCEEDED(m_controller.As(&controller3)) && controller3) {
        // The parent is a frameless Qt window whose density Qt reports
        // exactly; letting WebView2 also guess from the monitor it believes it
        // is on makes the two disagree right after a monitor switch.
        controller3->put_ShouldDetectMonitorScaleChanges(FALSE);
        controller3->put_RasterizationScale(scale);
    } else {
        AiLog::warn(QStringLiteral(
          "dpi change: ICoreWebView2Controller3 unavailable, bounds only"));
    }
}

void WebView2Host::resizeController()
{
    if (m_controller) {
        // When the widget is hidden (another tab selected), QTabWidget shrinks
        // it to a tiny size (e.g. 100x30). Do not push that size to the
        // controller — keep its last real bounds so the page isn't rendered
        // into a degenerate 100x30 box that shows blank on return.
        if (!isVisible()) {
            return;
        }
        // WebView2 works in physical pixels; Qt's own idea of the density is
        // not trustworthy here. During a monitor change Qt reports the new
        // scale through the screen first and updates the widget's DPR a message
        // later - measured: "raster scale 2.000 (widget dpr 1.000)", and an
        // external move can leave the widget's DPR at the old value for good
        // while the platform has already given the window its new pixel size.
        //
        // Ask Windows for the real client area instead. Its ratio to the
        // widget's logical width IS the density the page has to be drawn with,
        // and it is right in every ordering:
        //  * window physically unchanged (old DPR lagging): ratio 1, page drawn
        //    1:1 into the pixels that exist - no clipping;
        //  * window grown to 2x physical pixels: ratio 2, page drawn dense;
        //  * window also doubled its logical size: ratio 1, page laid out for
        //    the bigger box (that part is enforceUserSize()'s business).
#ifdef Q_OS_WIN
        RECT client{};
        if (GetClientRect(reinterpret_cast<HWND>(winId()), &client) &&
            client.right > 0 && client.bottom > 0) {
            const int physW = client.right;
            const int physH = client.bottom;
            const qreal scale =
              width() > 0 ? qreal(physW) / qreal(width()) : devicePixelRatioF();
            syncRasterScale(scale);
            // QTabWidget shrinks an inactive page to ~100x30; never let the
            // controller render into a degenerate surface.
            if (physW < 200 || physH < 100) {
                AiLog::debug(
                  QStringLiteral("resizeController: ignored tiny %1x%2")
                    .arg(physW)
                    .arg(physH));
                return;
            }
            RECT bounds{ 0, 0, physW, physH };
            AiLog::debug(QStringLiteral("resizeController: widget=%1x%2 "
                                        "physical=%3x%4 scale=%5")
                           .arg(size().width())
                           .arg(size().height())
                           .arg(physW)
                           .arg(physH)
                           .arg(scale, 0, 'f', 3));
            m_controller->put_Bounds(bounds);
            return;
        }
#endif
        if (m_rasterScale <= 0.0) {
            syncRasterScale(devicePixelRatioF());
        }
        const QSize sz = size() * m_rasterScale;
        // QTabWidget shrinks an inactive page to ~100x30. Ignore any
        // degenerate geometry regardless of whether hide() or resize() came
        // first, so the controller never renders into a tiny box.
        if (sz.width() < 200 || sz.height() < 100) {
            AiLog::debug(
              QStringLiteral("resizeController: ignored tiny %1x%2")
                .arg(sz.width())
                .arg(sz.height()));
            return;
        }
        RECT bounds;
        bounds.left = 0;
        bounds.top = 0;
        bounds.right = std::max(1, sz.width());
        bounds.bottom = std::max(1, sz.height());
        AiLog::debug(
          QStringLiteral("resizeController: widget=%1x%2 bounds=%3x%4")
            .arg(size().width())
            .arg(size().height())
            .arg(bounds.right)
            .arg(bounds.bottom));
        m_controller->put_Bounds(bounds);
    }
}

void WebView2Host::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    resizeController();
}

void WebView2Host::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    AiLog::info(QStringLiteral("WebView2 showEvent [%1]")
                  .arg(m_userDataFolder.section(QLatin1Char('/'), -1)));
    if (m_controller) {
        // IsVisible is TRUE from controller creation until Close(): it is
        // never toggled, so there is no FALSE->TRUE cycle to replay here.
        m_controller->NotifyParentWindowPositionChanged();
    }
    resizeController();
}

void WebView2Host::applyDpiChange(qreal scale)
{
    if (!m_controller || scale <= 0.0) {
        return;
    }
    const QString label = m_userDataFolder.section(QLatin1Char('/'), -1);
    AiLog::info(QStringLiteral("dpi change: scale=%1 [%2]")
                  .arg(scale, 0, 'f', 3)
                  .arg(label));
    // Two separate things have to follow the new monitor:
    //  * the rasterisation scale, i.e. how many real pixels the page is drawn
    //    with - without it the page keeps the density of the old monitor and
    //    looks blurry (150%) or cramped (100% -> 200%);
    //  * the bounds, which are expressed in physical pixels. A pure DPI change
    //    does not resize the Qt widget, so nothing else would recompute them.
    //
    // Both live on ICoreWebView2Controller3 (runtime 1.0.774+). On an older
    // runtime nothing is lost: the bounds are still recomputed below, and the
    // page keeps the scale it had.
    syncRasterScale(scale);
    resizeController();
    // Moving a window across monitors is also a move as far as WebView2's
    // occlusion/composition bookkeeping is concerned.
    m_controller->NotifyParentWindowPositionChanged();
    forceRepaint();
}

void WebView2Host::notifyHostMoved()
{
    if (!m_controller) {
        return;
    }
    // Moving the top-level window does not change the control's bounds, so
    // WebView2 only learns about it through this call. Skipping it leaves the
    // browser compositing for the *old* screen position, which is what makes a
    // parked-and-restored window come back as an empty white surface.
    m_controller->NotifyParentWindowPositionChanged();
    AiLog::debug(QStringLiteral("notifyHostMoved [%1]")
                   .arg(m_userDataFolder.section(QLatin1Char('/'), -1)));
}

void WebView2Host::restoreSurface()
{
    if (!m_controller) {
        return;
    }
    const QString label = m_userDataFolder.section(QLatin1Char('/'), -1);
    AiLog::info(QStringLiteral("restoreSurface [%1]").arg(label));
    m_reshownAt.start();

    // Order matters: position -> real bounds -> foreground tab -> repaint.
    // While the window was off-screen or minimized the controller may have
    // ended up with a zero-sized surface; handing it the real bounds first
    // makes Chromium allocate a usable one before anything asks it to paint.
    m_controller->NotifyParentWindowPositionChanged();
    resizeController();
    activatePage();
    forceRepaint();
}

void WebView2Host::setMemoryUsageTargetLevel(bool low)
{
    if (!m_webView) {
        return;
    }
    Microsoft::WRL::ComPtr<ICoreWebView2_19> webView19;
    if (FAILED(m_webView.As(&webView19)) || !webView19) {
        // Runtime older than 1.0.1774.30: nothing to do, everything keeps
        // behaving exactly as before this method existed.
        AiLog::debug(QStringLiteral("memory level: ICoreWebView2_19 unavailable"));
        return;
    }
    const HRESULT hr = webView19->put_MemoryUsageTargetLevel(
      low ? COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW
          : COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
    const QString label = m_userDataFolder.section(QLatin1Char('/'), -1);
    if (FAILED(hr)) {
        AiLog::warn(QStringLiteral("memory level %1 [%2] FAILED hr=%3")
                      .arg(low ? QStringLiteral("LOW") : QStringLiteral("NORMAL"),
                           label)
                      .arg(static_cast<qulonglong>(hr), 0, 16));
        return;
    }
    AiLog::info(QStringLiteral("memory level %1 [%2]")
                  .arg(low ? QStringLiteral("LOW") : QStringLiteral("NORMAL"),
                       label));
}

void WebView2Host::forceRepaint()
{
    // Several call sites (showEvent, showForRequest, onTabChanged, injection)
    // can request a repaint for the very same event-loop turn. Only the first
    // one performs the bounds nudge; the rest are coalesced.
    if (!m_controller || !isVisible() || m_repaintPending) {
        return;
    }
    // Same physical size the bounds are derived from in resizeController():
    // taking it from Qt's DPR would nudge with a stale number and put the
    // wrong density back on screen.
    int w = 2;
    int h = 2;
#ifdef Q_OS_WIN
    RECT client{};
    if (GetClientRect(reinterpret_cast<HWND>(winId()), &client) &&
        client.right > 1 && client.bottom > 1) {
        w = client.right;
        h = client.bottom;
    } else
#endif
    {
        const qreal scale =
          m_rasterScale > 0.0 ? m_rasterScale : devicePixelRatioF();
        const QSize sz = size() * scale;
        w = std::max(2, sz.width());
        h = std::max(2, sz.height());
    }
    AiLog::debug(QStringLiteral("forceRepaint [%1]: %2x%3")
                   .arg(m_userDataFolder.section(QLatin1Char('/'), -1))
                   .arg(w)
                   .arg(h));

    // A genuine bounds change makes Chromium re-composite the surface.
    // Restoring the exact size on the next event-loop turn leaves the page's
    // layout unchanged from its point of view.
    m_repaintPending = true;
    RECT nudged = { 0, 0, w - 1, h };
    m_controller->put_Bounds(nudged);
    QTimer::singleShot(0, this, [this, w, h]() {
        if (m_controller && isVisible()) {
            RECT real = { 0, 0, w, h };
            m_controller->put_Bounds(real);
        }
        m_repaintPending = false;
    });

    // QTabWidget resizes and repositions hidden pages; keep WebView2's own
    // parent-window bookkeeping in sync too.
    m_controller->NotifyParentWindowPositionChanged();
}

void WebView2Host::capturePageTo(const QString& filePath)
{
    if (!m_webView) {
        return;
    }
    auto done =
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
        [filePath](HRESULT result, LPCWSTR returnObjectAsJson) -> HRESULT {
            if (FAILED(result) || !returnObjectAsJson) {
                AiLog::warn(QStringLiteral("capturePageTo: CDP call failed"));
                return result;
            }
            const QJsonDocument doc = QJsonDocument::fromJson(
              QString::fromWCharArray(returnObjectAsJson).toUtf8());
            const QString b64 =
              doc.object().value(QStringLiteral("data")).toString();
            if (b64.isEmpty()) {
                AiLog::warn(QStringLiteral("capturePageTo: empty screenshot"));
                return S_OK;
            }
            QFile file(filePath);
            if (!file.open(QIODevice::WriteOnly)) {
                AiLog::warn(QStringLiteral("capturePageTo: cannot write file"));
                return S_OK;
            }
            const QByteArray bytes = QByteArray::fromBase64(b64.toLatin1());
            file.write(bytes);
            file.close();
            AiLog::info(
              QStringLiteral("capturePageTo: saved %1 bytes").arg(bytes.size()));
            return S_OK;
        });
    m_webView->CallDevToolsProtocolMethod(
      L"Page.captureScreenshot", L"{\"format\":\"png\"}", done.Get());
}

void WebView2Host::activatePage()
{
    if (!m_webView) {
        return;
    }
    const QString label = m_userDataFolder.section(QLatin1Char('/'), -1);
    AiLog::info(QStringLiteral("activatePage [%1]").arg(label));

    // Page.bringToFront is the CDP equivalent of the user selecting this
    // browser tab. It flips the page back to the foreground lifecycle state
    // (ScheduleFullRedraw + resume of the renderer) without touching the DOM,
    // the JS heap or the conversation. Unlike Reload()/Navigate() the chat
    // history survives, so this is safe to run on every send.
    auto done =
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
        [label](HRESULT result, LPCWSTR returnObjectAsJson) -> HRESULT {
            Q_UNUSED(returnObjectAsJson)
            if (FAILED(result)) {
                AiLog::warn(QStringLiteral("Page.bringToFront failed [%1], hr=%2")
                              .arg(label)
                              .arg(static_cast<qulonglong>(result), 0, 16));
            }
            return S_OK;
        });
    m_webView->CallDevToolsProtocolMethod(
      L"Page.bringToFront", L"{}", done.Get());
}

void WebView2Host::hideEvent(QHideEvent* event)
{
    QWidget::hideEvent(event);
    AiLog::info(QStringLiteral("WebView2 hideEvent [%1] (tab-level hide, "
                               "controller left visible)")
                  .arg(m_userDataFolder.section(QLatin1Char('/'), -1)));
    // DELIBERATELY NO put_IsVisible(FALSE) here.
    //
    // This event fires when QTabWidget selects another page - "this tab is in
    // the background", not "the app window is gone". The renderer must keep
    // running, so the control's IsVisible is left untouched.
    //
    // There is no counterpart to add either: hiding the host HWND (rather than
    // the tab) kills the renderer permanently on this runtime - CDP callbacks
    // stop firing and nothing brings the page back. Both variants were measured
    // on 2026-11-08:
    //   * put_IsVisible(FALSE) on close -> blank after re-open;
    //   * just hide() with no API call at all -> blank after re-open.
    // That is why AiConversationWindow::closeEvent parrots the close by parking
    // the window offscreen instead of hiding it, and why this class exposes
    // restoreSurface() but no "hide" method.
}

#endif
