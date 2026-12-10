// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "webview2host.h"
#include "ai/ailogging.h"

#ifdef Q_OS_WIN

#include <QElapsedTimer>
#include <QFile>
#include <QHideEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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
    const QString host = QUrl(QString::fromWCharArray(uri)).host();
    CoTaskMemFree(uri);
    // The page may route inside the SPA, but it must stay on the provider's
    // own host. A screenshot must never be injected into a third-party page
    // reached via an external link or a redirect.
    return !m_expectedHost.isEmpty() && host == m_expectedHost;
}

void WebView2Host::injectFile(const QString& filePath)
{
    if (!m_webView) {
        AiLog::warn(QStringLiteral("injectFile: no webView (controller gone)"));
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

    // A control that was just re-shown (the user closed and re-opened the
    // conversation window) is still allocating a new composition surface.
    // DOM commands issued in that gap are dropped, so let it settle first.
    constexpr int kReshowSettleMs = 400;
    if (m_reshownAt.isValid() && m_reshownAt.elapsed() < kReshowSettleMs) {
        const int wait = kReshowSettleMs - static_cast<int>(m_reshownAt.elapsed());
        AiLog::info(
          QStringLiteral("injectFile: waiting %1ms for the re-shown surface")
            .arg(wait));
        QTimer::singleShot(wait, this, [this, filePath]() {
            activatePage();
            findAndInject(filePath, 10);
        });
        return;
    }
    findAndInject(filePath, 10);
}

void WebView2Host::findAndInject(const QString& filePath, int retriesLeft)
{
    if (!m_webView || retriesLeft <= 0) {
        // Info level: a frozen/blank renderer shows up here as ten silent
        // nodeId=0 retries, so this must be visible without AISHOT_AI_DEBUG.
        AiLog::warn(QStringLiteral(
          "injectFile: retry exhausted (file input never appeared)"));
        emit fileInjected(QStringLiteral("{\"error\":\"retry exhausted\"}"));
        return;
    }

    const quint64 ticket = ++m_injectTicket;

    // Watchdog. When the renderer is dormant the completion handler below is
    // NEVER invoked - the device-tools call just disappears and the whole send
    // dies silently, which is indistinguishable from "nothing happened". Give
    // every attempt a hard deadline and re-arm the page when it expires.
    QTimer::singleShot(1200, this, [this, filePath, retriesLeft, ticket]() {
        if (ticket != m_injectTicket) {
            return; // attempt already finished or was superseded
        }
        AiLog::warn(QStringLiteral(
                      "injectFile: CDP timed out (retries left=%1), re-activating page")
                      .arg(retriesLeft - 1));
        activatePage();
        findAndInject(filePath, retriesLeft - 1);
    });

    // Step 1: get the document root node id. Use pierce so the search can
    // reach into Shadow DOM (Doubao hides its file input there).
    auto docCallback =
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
        [this, filePath, retriesLeft, ticket](
          HRESULT result, LPCWSTR returnObjectAsJson) -> HRESULT {
            if (ticket != m_injectTicket) {
                return S_OK; // stale attempt
            }
            if (FAILED(result) || !returnObjectAsJson) {
                AiLog::warn(
                  QStringLiteral("injectFile getDocument failed"));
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
                return E_FAIL;
            }
            const QJsonObject query = {
                { QStringLiteral("nodeId"), nodeId },
                { QStringLiteral("pierce"), true },
                { QStringLiteral("selector"),
                  QStringLiteral("input[type=file]") }
            };
            const QString queryJson =
              QString::fromUtf8(QJsonDocument(query).toJson(
                QJsonDocument::Compact));
            auto queryCallback =
              Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
                [this, filePath, retriesLeft, ticket](
                  HRESULT r2, LPCWSTR queryResult) -> HRESULT {
                    if (ticket != m_injectTicket) {
                        return S_OK; // stale attempt
                    }
                    if (FAILED(r2) || !queryResult) {
                        AiLog::warn(QStringLiteral(
                          "injectFile querySelector failed"));
                        return r2;
                    }
                    const QJsonDocument qd = QJsonDocument::fromJson(
                      QString::fromWCharArray(queryResult).toUtf8());
                    const int inputNodeId =
                      qd.object().value(QStringLiteral("nodeId")).toInt(-1);
                    // nodeId 0 means the selector matched nothing. The page's
                    // SPA may not have rendered the input yet (Doubao loads
                    // slowly); retry after a short delay.
                    if (inputNodeId <= 0) {
                        AiLog::debug(QStringLiteral(
                                       "injectFile: input not ready "
                                       "(nodeId=%1), retries left=%2")
                                       .arg(inputNodeId)
                                       .arg(retriesLeft - 1));
                        ++m_injectTicket; // cancel this attempt's watchdog
                        QTimer::singleShot(500, this, [this, filePath,
                                                       retriesLeft]() {
                            findAndInject(filePath, retriesLeft - 1);
                        });
                        return S_OK;
                    }
                    AiLog::info(
                      QStringLiteral("injectFile: input nodeId=%1")
                        .arg(inputNodeId));
                    ++m_injectTicket; // DOM step done; own watchdog below
                    setFileInputFiles(filePath, QString::number(inputNodeId));
                    return S_OK;
                });
            m_webView->CallDevToolsProtocolMethod(
              L"DOM.querySelector", queryJson.toStdWString().c_str(),
              queryCallback.Get());
            return S_OK;
        });
    // getDocument with pierce=true so shadow DOM is reachable.
    m_webView->CallDevToolsProtocolMethod(
      L"DOM.getDocument", L"{\"pierce\":true}", docCallback.Get());
}

void WebView2Host::setFileInputFiles(const QString& filePath,
                                     const QString& nodeId)
{
    // CDP expects backslash-separated Windows paths.
    QString nativePath = filePath;
    nativePath.replace(QLatin1Char('/'), QLatin1Char('\\'));
    const QJsonObject params = {
        { QStringLiteral("nodeId"), nodeId.toInt() },
        { QStringLiteral("files"), QJsonArray{ nativePath } }
    };
    const QString json =
      QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact));
    const quint64 ticket = ++m_injectTicket;

    // Report a dormant renderer instead of failing silently. Deliberately no
    // retry here: re-issuing DOM.setFileInputFiles makes the page upload the
    // same image twice (observed on Doubao).
    QTimer::singleShot(3000, this, [this, ticket]() {
        if (ticket != m_injectTicket) {
            return;
        }
        AiLog::warn(QStringLiteral(
          "injectFile: setFileInputFiles never completed - renderer is not "
          "responding to CDP"));
        emit fileInjected(
          QStringLiteral("{\"error\":\"cdp timeout\"}"));
    });

    auto done = Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
      [this, ticket](HRESULT result, LPCWSTR returnObjectAsJson) -> HRESULT {
          if (ticket != m_injectTicket) {
              return S_OK;
          }
          ++m_injectTicket; // cancel the timeout above
          emit fileInjected(
            QString::fromWCharArray(returnObjectAsJson ? returnObjectAsJson
                                                       : L"{}"));
          // Note: DOM.setFileInputFiles already fires the input's change event
          // (it simulates the user choosing a file). Dispatching another change
          // here would cause the page to upload the image twice (observed on
          // Doubao as duplicate images). So we do NOT dispatch change manually.
          return S_OK;
      });
    m_webView->CallDevToolsProtocolMethod(
      L"DOM.setFileInputFiles", json.toStdWString().c_str(), done.Get());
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
  const std::function<void(const QString&)>& done)
{
    if (!m_webView) {
        return;
    }
    const QJsonObject params = {
        { QStringLiteral("expression"), script },
        { QStringLiteral("returnByValue"), true }
    };
    const QString json =
      QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact));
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
        m_webView->CallDevToolsProtocolMethod(
          L"Input.dispatchMouseEvent", json.toStdWString().c_str(), nullptr);
    };
    send("mouseMoved", 0, 0);
    send("mousePressed", 1, 1);
    // Press and release in separate turns: frameworks that arm their click
    // handler on the release need the two events to be in different tasks.
    QTimer::singleShot(50, this, [this, x, y]() {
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
        m_webView->CallDevToolsProtocolMethod(
          L"Input.dispatchMouseEvent", json.toStdWString().c_str(), nullptr);
    });
}

void WebView2Host::insertPrompt(const QString& text)
{
    if (!m_webView || text.isEmpty()) {
        return;
    }
    evalJson(QString::fromLatin1(kFocusEditorScript),
             [this, text](const QString& focusResult) {
                 if (!m_webView ||
                     focusResult != QStringLiteral("focused")) {
                     AiLog::warn(QStringLiteral(
                       "insertPrompt: no composer to type into"));
                     return;
                 }
                 const QJsonObject params = { { QStringLiteral("text"),
                                               text } };
                 const QString json = QString::fromUtf8(
                   QJsonDocument(params).toJson(QJsonDocument::Compact));
                 m_webView->CallDevToolsProtocolMethod(
                   L"Input.insertText", json.toStdWString().c_str(), nullptr);
                 AiLog::info(QStringLiteral("insertPrompt: %1 chars")
                               .arg(text.size()));
             });
}

void WebView2Host::autoSend()
{
    if (!m_webView) {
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
    auto self = step;
    *step = [this, ticket, self](int left) {
        if (!m_webView || ticket != m_autoSendTicket) {
            return;
        }
        if (left <= 0) {
            AiLog::warn(QStringLiteral(
              "autoSend: gave up, the send control never became ready"));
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
                               if (!m_webView || ticket != m_autoSendTicket ||
                                   focusResult != QStringLiteral("focused")) {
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
                               m_webView->CallDevToolsProtocolMethod(
                                 L"Input.dispatchKeyEvent",
                                 json.toStdWString().c_str(),
                                 nullptr);
                               QJsonObject up = down;
                               up[QStringLiteral("type")] =
                                 QStringLiteral("keyUp");
                               up.remove(QStringLiteral("text"));
                               m_webView->CallDevToolsProtocolMethod(
                                 L"Input.dispatchKeyEvent",
                                 QString::fromUtf8(
                                   QJsonDocument(up).toJson(
                                     QJsonDocument::Compact))
                                   .toStdWString()
                                   .c_str(),
                                 nullptr);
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
