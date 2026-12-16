// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

// The visible half of scroll capture: a compact control bar with a live preview,
// a frame drawn around the region that is being captured, and the window shown
// when a long picture is finished.
//
// None of these may end up inside the stitched picture, and none of them may steal
// focus from the window being scrolled: the bar and the preview are placed outside
// the region wherever there is room, marked "excluded from capture" so Windows
// leaves them out of grabs, and created with WS_EX_NOACTIVATE so clicking them does
// not move focus away from the target.

#include "scroll/scrollcapturer.h"
#include "scroll/scrollsession.h"

#include <QImage>
#include <QWidget>

class QLabel;
class QPushButton;
class QSpinBox;
class QTimer;

namespace scroll {

class ScrollWindow : public QWidget
{
    Q_OBJECT
public:
    explicit ScrollWindow(const CaptureRegion& region, QWidget* parent = nullptr);

    void setStatus(const QString& text);
    // `content` is the scrolling area only; topBar / bottomBar are the fixed
    // bars kept aside by the session and are drawn once at the ends of the
    // preview thumbnail. No full-size composition is done here - only the tiny
    // scaled strips are combined, so the preview follows the final picture's
    // aspect without cropping/copying the canvas.
    void setPreview(const QImage& content,
                    int totalRows,
                    const QImage& topBar = QImage(),
                    const QImage& bottomBar = QImage());
    void setState(ScrollSession::State state, ScrollSession::Mode mode);
    // Reflected into the spin boxes without emitting bandsChanged.
    void setIgnoreBands(int top, int bottom);

signals:
    void modeRequested(int mode);
    void pauseRequested();
    void finishRequested();
    void cancelRequested();
    void bandsChanged(int top, int bottom);

protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void buildUi();
    void placeBesideRegion();
    void applyChrome();
    void refreshButtons();

    CaptureRegion m_region;
    QLabel* m_title{ nullptr };
    QLabel* m_stateLabel{ nullptr };
    QLabel* m_status{ nullptr };
    QLabel* m_preview{ nullptr };
    QLabel* m_previewCaption{ nullptr };
    QPushButton* m_manualButton{ nullptr };
    QPushButton* m_autoButton{ nullptr };
    QPushButton* m_pauseButton{ nullptr };
    QPushButton* m_finishButton{ nullptr };
    QPushButton* m_cancelButton{ nullptr };
    QSpinBox* m_topBand{ nullptr };
    QSpinBox* m_bottomBand{ nullptr };
    ScrollSession::State m_state{ ScrollSession::State::Idle };
    ScrollSession::Mode m_mode{ ScrollSession::Mode::Manual };
    bool m_closingForSession{ false };
};

// A 3px frame drawn *around* the captured region - outside it, so it can never be
// part of a grab.
class ScrollRegionRing : public QWidget
{
    Q_OBJECT
public:
    explicit ScrollRegionRing(const QRect& logicalRegion, QWidget* parent = nullptr);

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    QRect m_region;
};

// Shows the finished long picture: copy to the clipboard, save to a file, close.
// Copies before showing, so the session can free its canvas immediately.
void showScrollResult(const QImage& longImage);

} // namespace scroll
