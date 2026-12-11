// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "scrollcapturer.h"

#include <QGuiApplication>
#include <QScreen>
#include <QVector>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

namespace scroll {

namespace {

#ifdef Q_OS_WIN

// The physical origin of a monitor.
//
// A per-monitor-DPI-aware process gets monitor rectangles in desktop pixels, so
// this is the authoritative mapping between a QScreen (logical) and GDI (physical)
// without assuming that the desktop scales uniformly. Monitors are matched by
// device name, the same identifier QScreen::name() reports.
bool physicalOriginFor(const QString& screenName, QPoint* origin)
{
    struct Collector
    {
        const QString* wanted;
        QPoint result{ 0, 0 };
        bool found{ false };
    } collector{ &screenName, QPoint(0, 0), false };

    auto callback = [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
        auto* state = reinterpret_cast<Collector*>(data);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(MONITORINFOEXW);
        if (::GetMonitorInfoW(monitor, &info) == FALSE) {
            return TRUE;
        }
        const QString device = QString::fromWCharArray(info.szDevice);
        if (device.compare(*state->wanted, Qt::CaseInsensitive) == 0) {
            state->result =
              QPoint(info.rcMonitor.left, info.rcMonitor.top);
            state->found = true;
            return FALSE; // stop enumerating
        }
        return TRUE;
    };
    ::EnumDisplayMonitors(
      nullptr, nullptr, callback, reinterpret_cast<LPARAM>(&collector));
    if (collector.found) {
        *origin = collector.result;
        return true;
    }
    return false;
}

// Fallback used when the monitor cannot be matched by name: lay the monitors out
// by summing the physical width/height of everything to the left/above, which is
// the same rule ScreenGrabber::cropToMonitor() uses for mixed DPI.
QPoint summedPhysicalOrigin(const QRect& targetLogical)
{
    QPoint origin(0, 0);
    const QList<QScreen*> screens = QGuiApplication::screens();
    for (QScreen* screen : screens) {
        const QRect geom = screen->geometry();
        const qreal dpr = screen->devicePixelRatio();
        if (geom.x() + geom.width() <= targetLogical.x()) {
            origin.setX(origin.x() + qRound(geom.width() * dpr));
        }
        if (geom.y() + geom.height() <= targetLogical.y()) {
            origin.setY(origin.y() + qRound(geom.height() * dpr));
        }
    }
    return origin;
}

#endif // Q_OS_WIN

} // namespace

bool resolveRegion(const QRect& logicalRect, CaptureRegion* region, QString* error)
{
    if (region == nullptr) {
        return false;
    }
    *region = CaptureRegion();
    if (error != nullptr) {
        error->clear();
    }
    if (logicalRect.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("选区为空");
        }
        return false;
    }
    const QList<QScreen*> screens = QGuiApplication::screens();
    int index = -1;
    for (int i = 0; i < screens.size(); ++i) {
        if (screens.at(i)->geometry().contains(logicalRect)) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        // Not inside one screen: either it hangs over an edge, or it spans two.
        // Both are refused explicitly - the request is one pixel scale per
        // session, and silently rescaling half the picture would ruin the text.
        const bool touchesAny = std::any_of(
          screens.cbegin(), screens.cend(), [&logicalRect](const QScreen* s) {
              return s->geometry().intersects(logicalRect);
          });
        if (error != nullptr) {
            *error = touchesAny
                       ? QStringLiteral("选区跨越了屏幕边界（或超出屏幕），"
                                        "长截图需要选区完整位于一块屏幕内")
                       : QStringLiteral("选区不在任何屏幕上");
        }
        return false;
    }
    QScreen* screen = screens.at(index);
    const QRect screenLogical = screen->geometry();
    const qreal dpr = screen->devicePixelRatio();
    if (dpr <= 0.0) {
        if (error != nullptr) {
            *error = QStringLiteral("无法获取屏幕缩放比例");
        }
        return false;
    }

    QPoint physicalOrigin(0, 0);
    bool originKnown = false;
#ifdef Q_OS_WIN
    originKnown = physicalOriginFor(screen->name(), &physicalOrigin);
#endif
    if (!originKnown) {
        physicalOrigin = summedPhysicalOrigin(logicalRect);
    }

    const QPoint offset = logicalRect.topLeft() - screenLogical.topLeft();
    const QSize physicalSize(qRound(logicalRect.width() * dpr),
                             qRound(logicalRect.height() * dpr));
    if (physicalSize.width() < 16 || physicalSize.height() < 16) {
        if (error != nullptr) {
            *error = QStringLiteral("选区太小，无法进行长截图");
        }
        return false;
    }

    region->logical = logicalRect;
    region->physical =
      QRect(physicalOrigin + QPoint(qRound(offset.x() * dpr),
                                    qRound(offset.y() * dpr)),
            physicalSize);
    region->dpr = dpr;
    region->screenIndex = index;
    region->screenName = screen->name();
    return true;
}

QImage grabRegion(const CaptureRegion& region)
{
#ifdef Q_OS_WIN
    if (!region.valid()) {
        return QImage();
    }
    const QRect rect = region.physical;
    HDC screenDc = ::GetDC(nullptr);
    if (screenDc == nullptr) {
        return QImage();
    }
    HDC memoryDc = ::CreateCompatibleDC(screenDc);
    HBITMAP bitmap =
      ::CreateCompatibleBitmap(screenDc, rect.width(), rect.height());
    QImage image;
    if (memoryDc != nullptr && bitmap != nullptr) {
        HGDIOBJ previous = ::SelectObject(memoryDc, bitmap);
        // CAPTUREBLT keeps layered windows (ours are excluded from capture anyway)
        // from leaving holes in the grab.
        const BOOL copied = ::BitBlt(memoryDc,
                                     0,
                                     0,
                                     rect.width(),
                                     rect.height(),
                                     screenDc,
                                     rect.left(),
                                     rect.top(),
                                     SRCCOPY | CAPTUREBLT);
        if (copied != FALSE) {
            image = QImage(rect.width(), rect.height(), QImage::Format_RGB32);
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = rect.width();
            info.bmiHeader.biHeight = -rect.height(); // top-down rows
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;
            if (::GetDIBits(memoryDc,
                            bitmap,
                            0,
                            rect.height(),
                            image.bits(),
                            &info,
                            DIB_RGB_COLORS) == 0) {
                image = QImage();
            }
        }
        ::SelectObject(memoryDc, previous);
    }
    if (bitmap != nullptr) {
        ::DeleteObject(bitmap);
    }
    if (memoryDc != nullptr) {
        ::DeleteDC(memoryDc);
    }
    ::ReleaseDC(nullptr, screenDc);
    return image;
#else
    Q_UNUSED(region)
    return QImage();
#endif
}

quintptr scrollTargetAt(const CaptureRegion& region, bool root)
{
#ifdef Q_OS_WIN
    if (!region.valid()) {
        return 0;
    }
    const POINT point{ region.physical.center().x(),
                       region.physical.center().y() };
    HWND window = ::WindowFromPoint(point);
    if (window == nullptr) {
        return 0;
    }
    if (root) {
        if (HWND ancestor = ::GetAncestor(window, GA_ROOT)) {
            window = ancestor;
        }
    }
    return reinterpret_cast<quintptr>(window);
#else
    Q_UNUSED(region)
    Q_UNUSED(root)
    return 0;
#endif
}

bool windowExists(quintptr window)
{
#ifdef Q_OS_WIN
    return window != 0 && ::IsWindow(reinterpret_cast<HWND>(window)) != FALSE;
#else
    Q_UNUSED(window)
    return false;
#endif
}

bool postWheel(quintptr window, const CaptureRegion& region, int notches)
{
#ifdef Q_OS_WIN
    if (window == 0 || notches == 0 || !region.valid()) {
        return false;
    }
    const QPoint point = region.physical.center();
    const WPARAM wheel =
      MAKEWPARAM(0, static_cast<short>(-WHEEL_DELTA * notches));
    const LPARAM position =
      MAKELPARAM(static_cast<short>(point.x() & 0xFFFF),
                 static_cast<short>(point.y() & 0xFFFF));
    return ::PostMessageW(
             reinterpret_cast<HWND>(window), WM_MOUSEWHEEL, wheel, position) !=
           FALSE;
#else
    Q_UNUSED(window)
    Q_UNUSED(region)
    Q_UNUSED(notches)
    return false;
#endif
}

bool sendWheelWithInput(const CaptureRegion& region, int notches)
{
#ifdef Q_OS_WIN
    if (!region.valid() || notches == 0) {
        return false;
    }
    POINT saved{ 0, 0 };
    const bool hadCursor = ::GetCursorPos(&saved) != FALSE;
    const QPoint target = region.physical.center();
    ::SetCursorPos(target.x(), target.y());

    INPUT input[2]{};
    input[0].type = INPUT_MOUSE;
    input[0].mi.dwFlags = MOUSEEVENTF_WHEEL;
    input[0].mi.mouseData =
      static_cast<DWORD>(static_cast<LONG>(-WHEEL_DELTA * notches));
    input[0].mi.time = 0;
    input[1] = input[0];
    input[1].mi.dwFlags = MOUSEEVENTF_WHEEL;
    input[1].mi.mouseData = 0; // a zero-delta wheel event flushes the queue
    const UINT sent = ::SendInput(2, input, sizeof(INPUT));

    if (hadCursor) {
        ::SetCursorPos(saved.x, saved.y);
    }
    return sent == 2;
#else
    Q_UNUSED(region)
    Q_UNUSED(notches)
    return false;
#endif
}

bool excludeFromCapture(quintptr window)
{
#ifdef Q_OS_WIN
    if (window == 0) {
        return false;
    }
    // 0x11 = WDA_EXCLUDEFROMCAPTURE (Windows 10 2004+). Older builds only know
    // WDA_MONITOR, which blanks the window instead of hiding it - still better
    // than a control bar baked into the picture.
    if (::SetWindowDisplayAffinity(reinterpret_cast<HWND>(window), 0x11) !=
        FALSE) {
        return true;
    }
    return ::SetWindowDisplayAffinity(reinterpret_cast<HWND>(window),
                                      WDA_MONITOR) != FALSE;
#else
    Q_UNUSED(window)
    return false;
#endif
}

bool setNoActivate(quintptr window)
{
#ifdef Q_OS_WIN
    if (window == 0) {
        return false;
    }
    HWND handle = reinterpret_cast<HWND>(window);
    LONG_PTR style = ::GetWindowLongPtrW(handle, GWL_EXSTYLE);
    style |= WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    ::SetWindowLongPtrW(handle, GWL_EXSTYLE, style);
    return true;
#else
    Q_UNUSED(window)
    return false;
#endif
}

} // namespace scroll
