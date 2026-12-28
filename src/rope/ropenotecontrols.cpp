// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ropewindow.h"
#include "ropenoteeditor.h"
#include "utils/uitheme.h"

#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QTextLayout>
#include <QTimer>

namespace {
constexpr int kNoteWidth = 158;
constexpr int kNoteHeight = 114;
constexpr int kInset = 13;
constexpr int kUndoMs = 8000;

QFont noteFont(QFont font, bool title)
{
    font.setPixelSize(title ? 14 : 13);
    font.setWeight(title ? QFont::DemiBold : QFont::Normal);
    return font;
}

QStringList previewLines(const QString& text, const QFont& font)
{
    // Bound work for very long notes. Text layout wraps by grapheme, including
    // CJK text and long words. The editor and clipboard retain the full text.
    // Locate the actual break before bounding either excerpt: even a very
    // long title must not consume the preview budget for the following lines.
    const auto split = text.indexOf('\n');
    const auto title = text.left(split < 0 ? 256 : qMin<qsizetype>(256, split));
    const auto excerpt = split < 0 ? QString() : text.mid(split + 1, 1024);
    const int width = kNoteWidth - 2 * kInset;
    const QFontMetrics heading(noteFont(font, true));
    const auto body = noteFont(font, false);
    const QFontMetrics metrics(body);
    const auto paragraphs = excerpt.split('\n');
    QStringList lines{ heading.elidedText(title.simplified(),
                                         Qt::ElideRight, width - 22) };
    for (int i = 0; i < paragraphs.size() && lines.size() < 4; ++i) {
        const auto paragraph = paragraphs.at(i).simplified();
        if (paragraph.isEmpty()) {
            continue;
        }
        QTextLayout layout(paragraph, body);
        QTextOption options;
        options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(options);
        layout.beginLayout();
        while (lines.size() < 4) {
            auto line = layout.createLine();
            if (!line.isValid()) {
                break;
            }
            line.setLineWidth(width);
            const int start = line.textStart();
            const int length = line.textLength();
            if (lines.size() == 3 && (start + length < paragraph.size() ||
                                      i + 1 < paragraphs.size())) {
                lines << metrics.elidedText(paragraph.mid(start).trimmed() + "…",
                                            Qt::ElideRight, width);
            } else {
                lines << paragraph.mid(start, length).trimmed();
            }
        }
        layout.endLayout();
    }
    return lines;
}
} // namespace

void RopeWindow::initNoteControls()
{
    auto& theme = UiTheme::instance();
    m_addNote = new QPushButton(this);
    m_addNote->setObjectName("ropeAddNote");
    m_addNote->setAccessibleName(tr("New note"));
    m_addNote->setToolTip(m_addNote->accessibleName());
    m_addNote->setFixedSize(40, 40);
    m_addNote->setFocusPolicy(Qt::NoFocus);
    m_addNote->setCursor(Qt::PointingHandCursor);
    theme.bindStyle(m_addNote, QStringLiteral(
      "QPushButton{background:%MAIN%;border:1px solid rgba(255,255,255,100);"
      "border-radius:20px;padding:0;}"
      "QPushButton:hover{border:2px solid %ON_MAIN%;}"
      "QPushButton:pressed{padding-top:3px;}"));
    const auto refreshIcon = [this] {
        QPixmap tile(44, 44);
        tile.setDevicePixelRatio(2);
        tile.fill(Qt::transparent);
        QPainter p(&tile);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(UiTheme::instance().onMain, 2.2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(3, 11, 19, 11);
        p.drawLine(11, 3, 11, 19);
        p.end();
        m_addNote->setIcon(QIcon(tile));
        m_addNote->setIconSize(QSize(22, 22));
    };
    connect(&theme, &UiTheme::changed, this, refreshIcon);
    refreshIcon();
    connect(m_addNote, &QPushButton::clicked, this, [this] { editNote(); });

    m_undoButton = new QPushButton(tr("Note deleted    Undo"), this);
    m_undoButton->setObjectName("ropeUndoNote");
    m_undoButton->setFocusPolicy(Qt::NoFocus);
    m_undoButton->setCursor(Qt::PointingHandCursor);
    theme.bindStyle(m_undoButton, QStringLiteral(
      "QPushButton{background:palette(text);color:palette(base);font-size:13px;"
      "border:1px solid palette(mid);border-radius:15px;padding:0 19px;}"
      "QPushButton:hover{background:%MAIN%;color:%ON_MAIN%;}"));
    m_undoButton->setFixedHeight(30);
    m_undoButton->hide();
    m_undoTimer = new QTimer(this);
    m_undoTimer->setSingleShot(true);
    connect(m_undoTimer, &QTimer::timeout, this, [this] {
        m_undoButton->hide();
        m_deletedNotes.clear();
    });
    connect(m_undoButton, &QPushButton::clicked, this, &RopeWindow::undoDelete);

    m_feedback = new QLabel(this);
    m_feedback->setObjectName("ropeNoteFeedback");
    m_feedback->setAlignment(Qt::AlignCenter);
    m_feedback->setAttribute(Qt::WA_TransparentForMouseEvents);
    theme.bindStyle(m_feedback, QStringLiteral(
      "QLabel{background:palette(text);color:palette(base);font-size:13px;"
      "border-radius:15px;padding:0 16px;}"));
    m_feedback->setFixedHeight(30);
    m_feedback->hide();
    m_feedbackTimer = new QTimer(this);
    m_feedbackTimer->setSingleShot(true);
    connect(m_feedbackTimer, &QTimer::timeout, this, [this] {
        m_feedback->hide();
        m_undoButton->setVisible(m_menuIndex < 0 && m_undoTimer->isActive());
    });
}

void RopeWindow::feedback(const QString& text)
{
    m_undoButton->hide();
    m_feedback->setText(text);
    m_feedback->adjustSize();
    m_feedback->move((width() - m_feedback->width()) / 2, height() - 33);
    m_feedback->show();
    m_feedbackTimer->start(1800);
}

void RopeWindow::editNote(const QString& id)
{
    m_clickTimer->stop();
    m_pendingClickId.clear();
    clearDeleteButton();
    if (m_editor) {
        if (m_editor->noteId() == id || !m_editor->finish()) {
            m_editor->raise();
            m_editor->activateWindow();
            return;
        }
    }
    auto& store = RopeStore::instance();
    if (!store.notesAvailable()) {
        feedback(tr("Cannot read notes. Check rope-notes.json."));
        return;
    }
    const auto* existing = store.findNote(id);
    if (!id.isEmpty() && !existing) {
        return;
    }
    auto* editor = new RopeNoteEditor(existing ? *existing : store.newNote(), this);
    m_editor = editor;
    connect(editor, &QDialog::finished, this, [this, editor](int result) {
        m_editor.clear();
        if (result == QDialog::Accepted && m_enabled) {
            showNote(editor->noteId());
        }
    });
    int anchor = m_addNote->geometry().center().x();
    for (int i = 0; i < m_cards.size(); ++i) {
        if (m_cards.at(i).id == id) {
            anchor = cardRect(i).center().x();
            break;
        }
    }
    const auto area = targetScreen()->availableGeometry().adjusted(6, 6, -6, -6);
    const int x = qBound(area.left(), geometry().left() + anchor - editor->width() / 2,
                         qMax(area.left(), area.right() - editor->width() + 1));
    const int y = qMax(area.top(), qMin(geometry().top() + height() - 32,
                                       area.bottom() - editor->height() + 1));
    editor->move(x, y);
    editor->show();
    editor->raise();
    editor->activateWindow();
}

void RopeWindow::showNote(const QString& id)
{
    if (!m_revealed) {
        reveal(true, false, 1500);
    }
    for (auto& card : m_cards) {
        if (card.id == id) {
            const auto visibleX = card.xTarget - m_scrollTarget;
            if (visibleX < 90 || visibleX > width() - 90) {
                m_scrollTarget = qBound(0., card.xTarget - width() / 2., maxScroll());
            }
            card.swingVel += 2.;
            startAnimation();
            break;
        }
    }
}

void RopeWindow::deleteNote(const QString& id)
{
    if (m_editor && m_editor->noteId() == id && !m_editor->finish()) {
        return;
    }
    auto& store = RopeStore::instance();
    const auto* note = store.findNote(id);
    if (!note) {
        return;
    }
    const auto removed = *note;
    if (!store.removeNote(id)) {
        feedback(tr("Could not delete this note."));
        return;
    }
    m_deletedNotes.append(removed);
    m_feedbackTimer->stop();
    m_feedback->hide();
    m_undoButton->adjustSize();
    m_undoButton->move((width() - m_undoButton->width()) / 2, height() - 33);
    m_undoButton->show();
    m_undoTimer->start(kUndoMs);
}

void RopeWindow::undoDelete()
{
    if (m_deletedNotes.isEmpty()) {
        return;
    }
    const auto note = m_deletedNotes.last();
    if (!RopeStore::instance().saveNote(note)) {
        feedback(tr("Could not restore this note. Try again."));
        m_undoTimer->start(kUndoMs);
        return;
    }
    m_deletedNotes.removeLast();
    if (m_deletedNotes.isEmpty()) {
        m_undoTimer->stop();
        m_undoButton->hide();
    } else {
        m_undoTimer->start(kUndoMs);
    }
    showNote(note.id);
}

void RopeWindow::prepareNote(Card& card, const RopeNote& note) const
{
    if (card.previewSource != note.text) {
        card.previewSource = note.text;
        card.preview = previewLines(note.text, font());
    }
    card.body = QRect(0, 0, kNoteWidth, kNoteHeight);
}

void RopeWindow::drawNote(QPainter& painter, const Card& card) const
{
    const auto& theme = UiTheme::instance();
    painter.save();
    painter.setClipRect(card.body.adjusted(8, 10, -8, -6));
    const int width = card.body.width() - 2 * kInset;
    const auto ink = theme.text;
    auto lineColor = theme.accent;
    lineColor.setAlpha(57);
    painter.setPen(QPen(lineColor, 1));
    painter.drawLine(kInset, 41, kInset + width, 41);
    // A small ruled page identifies a text card, even if its title is short.
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(theme.accent, 1.6, Qt::SolidLine, Qt::RoundCap));
    painter.drawRoundedRect(QRectF(kInset, 18, 13, 14), 3, 3);
    painter.drawLine(kInset + 1, 22, kInset + 12, 22);
    painter.drawLine(kInset + 4, 26, kInset + 9, 26);
    painter.setFont(noteFont(font(), true));
    painter.setPen(ink);
    painter.drawText(QRect(kInset + 22, 12, width - 22, 25),
                     Qt::AlignVCenter | Qt::TextSingleLine, card.preview.first());
    painter.setFont(noteFont(font(), false));
    painter.setPen(UiTheme::blend(ink, theme.panel, .18));
    for (int i = 1; i < card.preview.size(); ++i) {
        painter.drawText(QRect(kInset, 47 + (i - 1) * 20, width, 20),
                         Qt::AlignVCenter | Qt::TextSingleLine, card.preview.at(i));
    }
    painter.restore();
}
