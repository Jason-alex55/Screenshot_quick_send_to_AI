// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "prompteditor.h"
#include "utils/uitheme.h"

#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include <QTextDocument>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
// Limit the incoming text *before* Qt creates its undo record. Trimming the
// document afterwards would make Undo restore the oversized insertion.
class PromptText final : public QPlainTextEdit
{
public:
    PromptText(int limit, QWidget* parent)
      : QPlainTextEdit(parent)
      , m_limit(limit)
    {}

protected:
    void insertFromMimeData(const QMimeData* source) override
    {
        if (!m_limit || !source->hasText()) {
            QPlainTextEdit::insertFromMimeData(source);
            return;
        }
        auto text = source->text();
        text.replace("\r\n", "\n");
        const auto accepted = fit(text);
        if (!accepted.isEmpty()) {
            insertPlainText(accepted);
        }
    }

    void inputMethodEvent(QInputMethodEvent* event) override
    {
        if (m_limit && !event->commitString().isEmpty()) {
            event->setCommitString(fit(event->commitString(), event->replacementLength()),
                                   event->replacementStart(), event->replacementLength());
        }
        QPlainTextEdit::inputMethodEvent(event);
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (m_limit && !event->text().isEmpty() &&
            (event->text().front().isPrint() || event->key() == Qt::Key_Return ||
             event->key() == Qt::Key_Enter) &&
            !event->modifiers().testFlag(Qt::ControlModifier) &&
            fit(event->text()).size() < event->text().size()) {
            event->accept();
            return;
        }
        QPlainTextEdit::keyPressEvent(event);
    }

private:
    QString fit(const QString& text, int replaced = 0) const
    {
        const auto cursor = textCursor();
        int available = m_limit - (document()->characterCount() - 1) +
                        cursor.selectionEnd() - cursor.selectionStart() + replaced;
        if (available >= text.size()) {
            return text;
        }
        if (available > 0 && text.at(available - 1).isHighSurrogate()) {
            --available;
        }
        return text.left(qMax(0, available));
    }

    const int m_limit;
};
}

PromptEditor::PromptEditor(const QString& title, const QString& placeholder,
                           int limit, QWidget* parent)
  : QWidget(parent)
  , m_limit(limit)
{
    setObjectName("promptCard");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 10, 13, 11);
    layout->setSpacing(7);
    auto* header = new QHBoxLayout;
    header->setContentsMargins(23, 0, 0, 0);
    header->setSpacing(9);
    auto* caption = new QLabel(title, this);
    caption->setObjectName("promptCaption");
    header->addWidget(caption);
    header->addStretch();
    m_count = new QLabel(this);
    m_count->setObjectName("promptLength");
    m_count->setVisible(limit > 0);
    header->addWidget(m_count);
    m_clear = new QToolButton(this);
    m_clear->setObjectName("clearPrompt");
    m_clear->setText(tr("Clear"));
    m_clear->setCursor(Qt::PointingHandCursor);
    m_clear->setAccessibleName(tr("Clear prompt"));
    m_clear->setFixedHeight(24);
    header->addWidget(m_clear);
    layout->addLayout(header);

    m_edit = new PromptText(limit, this);
    m_edit->setAccessibleName(title);
    caption->setBuddy(m_edit);
    setFocusProxy(m_edit);
    m_edit->setPlaceholderText(placeholder);
    m_edit->setTabChangesFocus(true);
    m_edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_edit->setFrameShape(QFrame::NoFrame);
    m_edit->document()->setDocumentMargin(1);
    m_edit->installEventFilter(this);
    layout->addWidget(m_edit);
    UiTheme::instance().bindStyle(this, QStringLiteral(
      "QLabel#promptCaption{font-size:10.5pt;font-weight:600;color:palette(text);}"
      "QLabel#promptLength{font-size:9.5pt;color:palette(dark);}"
      "QToolButton#clearPrompt{color:palette(text);background:palette(base);"
      "border:1px solid transparent;border-radius:12px;padding:0 10px;}"
      "QToolButton#clearPrompt:disabled{color:palette(dark);background:transparent;}"
      "QToolButton#clearPrompt:hover:enabled{background:%TINT%;}"
      "QToolButton#clearPrompt:focus{border-color:palette(highlight);}"
      "QPlainTextEdit{background:transparent;border:none;padding:0;color:palette(text);"
      "font-size:11pt;selection-background-color:palette(highlight);"
      "selection-color:palette(highlighted-text);}"
      "QScrollBar:vertical{width:5px;background:transparent;}"
      "QScrollBar::handle:vertical{background:palette(mid);min-height:18px;border-radius:2px;}"
      "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}"
      "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent;}"));
    m_edit->ensurePolished();
    m_edit->setFixedHeight((limit ? 3 : 5) * m_edit->fontMetrics().lineSpacing() + 6);
    connect(&m_focus, &QVariantAnimation::valueChanged, this, [this] { update(); });
    connect(m_clear, &QToolButton::clicked, this, [this] {
        // Clearing through a cursor preserves Undo, unlike clear().
        auto cursor = m_edit->textCursor();
        cursor.select(QTextCursor::Document);
        cursor.removeSelectedText();
        m_edit->setFocus();
    });
    connect(m_edit->document(), &QTextDocument::contentsChange,
            this, [this](int pos, int, int added) { m_insertEnd = pos + added; });
    connect(m_edit, &QPlainTextEdit::textChanged, this, &PromptEditor::updateText);
    updateText();
}

void PromptEditor::setPrompt(const QString& text)
{
    // A settings refresh can follow each keystroke. Keep the cursor, a trailing
    // newline being typed, and the undo history when the saved value matches.
    if (m_edit->toPlainText().trimmed() != text.trimmed()) {
        const QSignalBlocker block(this);
        m_edit->setPlainText(text);
    }
}

void PromptEditor::updateText()
{
    const int length = m_edit->document()->characterCount() - 1;
    if (m_limit && length > m_limit) {
        // Trim just the excess insertion, retaining text after the caret and
        // treating a UTF-16 surrogate pair as indivisible.
        const QSignalBlocker block(m_edit);
        const int end = qMin(length, m_insertEnd);
        int start = qMax(0, end - (length - m_limit));
        if (start > 0 && m_edit->document()->characterAt(start).isLowSurrogate()) {
            --start;
        }
        QTextCursor cursor(m_edit->document());
        cursor.setPosition(start);
        cursor.setPosition(end, QTextCursor::KeepAnchor);
        cursor.joinPreviousEditBlock();
        cursor.removeSelectedText();
        cursor.endEditBlock();
    }
    const int size = m_edit->document()->characterCount() - 1;
    m_clear->setEnabled(size > 0);
    if (m_limit) {
        m_count->setText(QStringLiteral("%1 / %2").arg(size).arg(m_limit));
    }
    emit textEdited(m_edit->toPlainText());
}

bool PromptEditor::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_edit && (event->type() == QEvent::FocusIn ||
                              event->type() == QEvent::FocusOut)) {
        UiTheme::transition(m_focus, m_focus.currentValue().toReal(),
                            event->type() == QEvent::FocusIn ? 1. : 0., 150);
    }
    return QWidget::eventFilter(watched, event);
}

void PromptEditor::paintEvent(QPaintEvent*)
{
    const auto& t = UiTheme::instance();
    const qreal focus = m_focus.currentValue().toReal();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF area = QRectF(rect()).adjusted(1, 1, -1, -1);
    QLinearGradient surface(area.topLeft(), area.bottomRight());
    surface.setColorAt(0, UiTheme::blend(t.hover, t.accent, t.dark ? .095 : .045));
    surface.setColorAt(.73, t.hover);
    p.setBrush(surface);
    p.setPen(QPen(UiTheme::blend(t.border, t.accent, focus), 1 + .6 * focus));
    p.drawRoundedRect(area, 17, 17);
    p.setPen(Qt::NoPen);
    p.setBrush(t.accent);
    const auto spark = [&p](qreal x, qreal y, qreal radius) {
        QPainterPath path;
        path.moveTo(x, y - radius);
        path.quadTo(x + .8, y - .8, x + radius, y);
        path.quadTo(x + .8, y + .8, x, y + radius);
        path.quadTo(x - .8, y + .8, x - radius, y);
        path.quadTo(x - .8, y - .8, x, y - radius);
        p.drawPath(path);
    };
    spark(22, 24, 7 + focus * .6);
    spark(29, 17, 3.5);
}
