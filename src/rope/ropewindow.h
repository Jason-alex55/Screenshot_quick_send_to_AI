// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "ropestore.h"

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QPixmap>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QWidget>

#include <climits>

class QTimer;
class QPushButton;
class QLabel;
class RopeNoteEditor;
class QMouseEvent;
class QPaintEvent;
class QWheelEvent;
class QScreen;

// A clothesline for screenshots, pinned to the top edge of one monitor.
//
// Behaviour taken from PicRope (github.com/Renly1994/PicRope), re-implemented
// on Qt/Win32:
//   - the line is a quadratic curve whose sag grows with the number of cards
//     (18 + min(7, n) * 1.2 device-independent pixels)
//   - the window parks itself completely above the screen when collapsed; the
//     HWND stays visible and alive, only its position moves. Hiding it would
//     cost a full window rebuild plus WebView2-grade glitches.
//   - hovering the very top edge for 320 ms slides it down, leaving for
//     1200 ms slides it back up (220 ms ease-out)
//   - cards are 172 px apart, thumbnails at most 142 x 98 with a 7 px white
//     print border, each with a permanent random tilt and a spring swing
//
// Mouse handling: the window is click-through unless the cursor is actually
// over a card, so the 220 px strip does not eat clicks meant for the desktop.
class RopeWindow : public QWidget
{
    Q_OBJECT
public:
    static RopeWindow* instance();

    // Reads General/ropeEnabled + General/ropeSavePath and applies them.
    // Returns true when the rope is on screen (enabled).
    bool applySettings();
    bool isEnabled() const { return m_enabled; }

    void toggle();
    void reveal(bool shown, bool pin = false, int peekMs = 0);
    bool isRevealed() const { return m_revealed; }

    // Re-reads the manifest and rebuilds the cards.
    void refresh();

    // True when a floating card released at `globalPos` should land on the
    // rope: inside the strip's horizontal span and within the top band.
    bool acceptsDrop(const QPoint& globalPos);

    // Lands a card that was just added to the store. Animates it from
    // `fromRect` (global coordinates of the window it takes over from) onto
    // the line. `hideWhenStarting` is that window: it is hidden the moment the
    // flight is on screen, so the hand-off is invisible.
    void landNewShot(const QString& id,
                     const QRect& fromRect,
                     const QImage& source,
                     QWidget* hideWhenStarting = nullptr);

    // Screen the rope currently belongs to.
    QScreen* targetScreen();

    // Called when the AI window moves or the capture overlay opens: the rope
    // must not sit on top of a full-screen capture.
    void setCaptureActive(bool active);

signals:
    // Single click: open the picture for annotation in the capture overlay.
    void shotActivated(const QString& id);
    // Double click: copy to clipboard.
    void shotCopyRequested(const QString& id);
    void noteCopyRequested(const QString& text);
    // Either the delete button or the context menu asked for removal.
    void shotDeleteRequested(const QString& id, bool deleteFile);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    explicit RopeWindow(QWidget* parent = nullptr);
    ~RopeWindow() override = default;

    struct Card
    {
        QString id;
        QPixmap thumb;
        qint64 created = 0;
        QString previewSource; // Shared with the store, for cheap cache hits.
        QStringList preview; // Empty for pictures. Never render the full note.
        bool isNote() const { return !preview.isEmpty(); }
        qreal tilt = 0.0;
        QRect body;      // local rect of the white print
        QRect hitRect;   // body + swing margin, used for hit testing
        // animation state
        qreal x = 0.0;
        qreal xTarget = 0.0;
        qreal xVel = 0.0;
        qreal drop = 0.0;   // vertical landing bounce
        qreal dropVel = 0.0;
        qreal swing = 0.0;  // extra rotation on top of tilt
        qreal swingVel = 0.0;
        qreal scale = 1.0;
        qreal scaleVel = 0.0;
        qreal opacity = 1.0;
        bool placed = false;
        bool busy = false;  // being dragged / flying, skip idle motion
    };

    void rebuildCards();
    void layoutCards(bool immediately);
    qreal maxScroll() const;
    void initNoteControls();
    void positionNoteControls();
    void editNote(const QString& id = {});
    void showNote(const QString& id);
    void deleteNote(const QString& id);
    void undoDelete();
    void feedback(const QString& text);
    void prepareNote(Card& card, const RopeNote& note) const;
    void drawNote(QPainter& painter, const Card& card) const;
    void updateGeometryForScreen();
    void applyClickThrough(bool clickThrough);
    void startAnimation();
    void stopAnimationIfIdle();
    void stepAnimation(qreal dt);
    void tick();  // 30 ms edge poll

    qreal ropeYAt(qreal x) const;
    qreal currentSag() const;
    int indexAt(const QPoint& localPos) const;
    QRect cardRect(int index) const;
    void drawRope(QPainter& painter) const;
    void drawCard(QPainter& painter, const Card& card, int index) const;
    void drawClip(QPainter& painter, const QRectF& rect, qreal openAmount) const;

    // Right click on a card drops a single "delete" pill right under it. The
    // pill is drawn axis-aligned on top of every card (a rotated button is a
    // moving target), and clicking anywhere else puts it away again.
    QRect deleteButtonRect() const;
    void drawDeleteButton(QPainter& painter) const;
    void clearDeleteButton();

    QPushButton* m_addNote = nullptr;
    QPushButton* m_undoButton = nullptr;
    QLabel* m_feedback = nullptr;
    QTimer* m_feedbackTimer = nullptr;
    QTimer* m_undoTimer = nullptr;
    QPointer<RopeNoteEditor> m_editor;
    QList<RopeNote> m_deletedNotes;

    QList<Card> m_cards;
    QTimer* m_frameTimer = nullptr;
    QTimer* m_edgeTimer = nullptr;
    QTimer* m_clickTimer = nullptr;
    QElapsedTimer m_clock;

    QScreen* m_screen = nullptr;
    bool m_enabled = false;
    bool m_revealed = false;
    bool m_pinned = false;
    bool m_clickThrough = false;
    bool m_captureActive = false;
    qreal m_slide = 0.0;      // 0 = fully down, 1 = fully parked above
    qreal m_slideTarget = 1.0;
    qreal m_slideVel = 0.0;
    qreal m_scroll = 0.0;     // horizontal content offset
    qreal m_scrollTarget = 0.0;
    qreal m_scrollVel = 0.0;
    qreal m_ropeSag = 18.0;
    qreal m_sagVel = 0.0;
    int m_lastGeometryY = INT_MIN;
    int m_hoverIndex = -1;
    int m_pressedIndex = -1;
    int m_menuIndex = -1;          // card showing its delete button, -1 = none
    bool m_deleteHovered = false;
    QPoint m_pressPos;
    bool m_dragging = false;
    qint64 m_awaySince = 0;   // 0 = still inside
    qint64 m_edgeSince = 0;
    qint64 m_peekUntil = 0;
    QString m_pendingClickId;
};
