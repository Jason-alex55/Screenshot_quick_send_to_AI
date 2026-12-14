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

#ifdef Q_OS_WIN

// One reusable capture surface.
//
// Creating a compatible bitmap and converting it back with GetDIBits on every grab
// measured 37-49 ms for a 1200x950 region on a composited desktop - longer than the
// capture interval itself, which meant the content could move a whole viewport
// between two grabs and no placement could be found. A DIB section written directly
// by BitBlt removes the conversion: GDI paints into memory this process owns.
class GrabSurface
{
public:
    ~GrabSurface()
    {
        if (m_bitmap != nullptr) {
            ::DeleteObject(m_bitmap);
        }
        if (m_memoryDc != nullptr) {
            ::DeleteDC(m_memoryDc);
        }
        if (m_screenDc != nullptr) {
            ::ReleaseDC(nullptr, m_screenDc);
        }
    }

    // Captures `rect` of the desktop into the surface and returns a pointer to its
    // first row, or nullptr when GDI refused. Valid until the next grab.
    uchar* grab(const QRect& rect, int* stride)
    {
        if (!ensure(rect.width(), rect.height())) {
            return nullptr;
        }
        const BOOL copied = ::BitBlt(m_memoryDc,
                                     0,
                                     0,
                                     rect.width(),
                                     rect.height(),
                                     m_screenDc,
                                     rect.left(),
                                     rect.top(),
                                     SRCCOPY | CAPTUREBLT);
        if (copied == FALSE) {
            return nullptr;
        }
        *stride = m_width * 4;
        return static_cast<uchar*>(m_bits);
    }

private:
    bool ensure(int width, int height)
    {
        if (width <= 0 || height <= 0) {
            return false;
        }
        if (width == m_width && height == m_height && m_bits != nullptr) {
            return true;
        }
        if (m_screenDc == nullptr) {
            m_screenDc = ::GetDC(nullptr);
            if (m_screenDc == nullptr) {
                return false;
            }
        }
        if (m_memoryDc == nullptr) {
            m_memoryDc = ::CreateCompatibleDC(m_screenDc);
            if (m_memoryDc == nullptr) {
                return false;
            }
        }
        if (m_bitmap != nullptr) {
            ::SelectObject(m_memoryDc, m_previous);
            ::DeleteObject(m_bitmap);
            m_bitmap = nullptr;
        }
        m_bits = nullptr;
        m_width = 0;
        m_height = 0;

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height; // top-down rows, like a QImage
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        m_bitmap = ::CreateDIBSection(
          m_screenDc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (m_bitmap == nullptr || bits == nullptr) {
            if (m_bitmap != nullptr) {
                ::DeleteObject(m_bitmap);
                m_bitmap = nullptr;
            }
            return false;
        }
        m_previous = ::SelectObject(m_memoryDc, m_bitmap);
        m_bits = bits;
        m_width = width;
        m_height = height;
        return true;
    }

    HDC m_screenDc{ nullptr };
    HDC m_memoryDc{ nullptr };
    HBITMAP m_bitmap{ nullptr };
    HGDIOBJ m_previous{ nullptr };
    void* m_bits{ nullptr };
    int m_width{ 0 };
    int m_height{ 0 };
};

#endif

QImage grabRegion(const CaptureRegion& region)
{
#ifdef Q_OS_WIN
    if (!region.valid()) {
        return QImage();
    }
    static GrabSurface surface;
    int stride = 0;
    const uchar* bits = surface.grab(region.physical, &stride);
    if (bits == nullptr) {
        return QImage();
    }
    // The surface belongs to the next grab, so this one has to be copied out. That
    // copy is the price of never waiting on GDI twice per tick.
    return QImage(bits,
                  region.physical.width(),
                  region.physical.height(),
                  stride,
                  QImage::Format_RGB32)
      .copy();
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

bool escapePressed()
{
#ifdef Q_OS_WIN
    static bool wasDown = false;
    const SHORT state = ::GetAsyncKeyState(VK_ESCAPE);
    const bool down = (state & 0x8000) != 0;
    // The low bit is "pressed after the previous call" - and that, not the current
    // state, is what makes this reliable. GetAsyncKeyState is a snapshot: a tap of
    // 120 ms is invisible to a poll that happens to be skipped because the GUI thread
    // was busy composing a 20,000 row result. Measured here: the e2e missed the key in
    // 2 of 3 full runs with the snapshot alone. The low bit latches the press until it
    // is read, so it survives the stall.
    const bool pressedSince = (state & 0x0001) != 0;
    const bool rising = pressedSince || (down && !wasDown);
    wasDown = down;
    return rising;
#else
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
