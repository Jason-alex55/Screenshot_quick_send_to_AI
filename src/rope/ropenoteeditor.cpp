// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ropenoteeditor.h"
#include "utils/uitheme.h"

#include <QApplication>
#include <QCloseEvent>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QStyle>
#include <QVBoxLayout>
#include <QWindow>

RopeNoteEditor::RopeNoteEditor(const RopeNote& note, QWidget* parent)
  : QDialog(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
  , m_original(note)
  , m_saved(note.text)
{
    setObjectName("ropeNoteEditor");
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("Note"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 12, 16, 20);
    auto* paper = new QFrame(this);
    paper->setObjectName("notePaper");
    auto* shadow = new QGraphicsDropShadowEffect(paper);
    shadow->setColor(QColor(0, 0, 0, 68));
    shadow->setOffset(0, 4);
    shadow->setBlurRadius(16);
    paper->setGraphicsEffect(shadow);
    outer->addWidget(paper);

    auto* layout = new QVBoxLayout(paper);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(10);
    auto* header = new QHBoxLayout;
    auto* cancel = new QPushButton(tr("Cancel"), paper);
    auto* done = new QPushButton(tr("Done"), paper);
    cancel->setObjectName("noteCancel");
    done->setObjectName("noteDone");
    auto* title = new QLabel(windowTitle(), paper);
    title->setObjectName("noteTitle");
    title->setAlignment(Qt::AlignCenter);
    for (auto* button : { cancel, done }) {
        button->setAutoDefault(false);
        button->setCursor(Qt::PointingHandCursor);
        button->setMinimumSize(68, 32);
    }
    header->addWidget(cancel);
    header->addWidget(title, 1);
    header->addWidget(done);
    layout->addLayout(header);
    m_text = new QPlainTextEdit(paper);
    m_text->setObjectName("noteText");
    m_text->setAccessibleName(windowTitle());
    m_text->setPlaceholderText(tr("Write a note. The first line is the title."));
    m_text->setPlainText(note.text);
    m_text->moveCursor(QTextCursor::End);
    m_text->setTabChangesFocus(true);
    layout->addWidget(m_text, 1);
    m_status = new QLabel(paper);
    m_status->setObjectName("noteStatus");
    m_status->setAlignment(Qt::AlignCenter);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    UiTheme::instance().bindStyle(this, QStringLiteral(
      "QFrame#notePaper{background:palette(base);border:1px solid palette(mid);border-radius:23px;}"
      "QLabel{background:transparent;color:palette(text);border:0;}"
      "QLabel#noteTitle{font-size:16px;font-weight:600;}"
      "QLabel#noteStatus{font-size:12px;color:palette(dark);}"
      "QLabel#noteStatus[error=true]{color:palette(text);font-weight:600;}"
      "QPushButton{background:palette(alternate-base);color:palette(text);"
      "border:none;border-radius:16px;font-size:14px;padding:0 5px;}"
      "QPushButton:hover{background:palette(mid);}"
      "QPushButton#noteDone{background:%MAIN%;color:%ON_MAIN%;font-weight:600;}"
      "QPushButton#noteDone:hover{background:palette(highlight);color:palette(highlighted-text);}"
      "QPushButton:pressed{padding-top:2px;}"
      "QPlainTextEdit{background:palette(window);color:palette(text);border-radius:15px;"
      "border:1px solid transparent;padding:9px 10px;font-size:15px;}"
      "QPlainTextEdit:focus{border-color:palette(highlight);}"
      "QScrollBar:vertical{background:transparent;width:6px;margin:12px 1px;}"
      "QScrollBar::handle:vertical{background:palette(mid);min-height:22px;border-radius:2px;}"
      "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}"));
    status(tr("Saves automatically on this device"));
    resize(410, 296);
    setFocusProxy(m_text);
    m_text->setFocus();

    m_delay.setSingleShot(true);
    m_delay.setInterval(500);
    connect(m_text, &QPlainTextEdit::textChanged, this, [this] {
        m_delay.start();
        status(tr("Editing…"));
    });
    connect(&m_delay, &QTimer::timeout, this, &RopeNoteEditor::saveDraft);
    connect(cancel, &QPushButton::clicked, this, &RopeNoteEditor::reject);
    connect(done, &QPushButton::clicked, this, &RopeNoteEditor::finish);
    auto* shortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
    connect(shortcut, &QShortcut::activated, this, &RopeNoteEditor::finish);
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        if (isVisible()) {
            saveDraft();
        }
    });
}

void RopeNoteEditor::status(const QString& text, bool error)
{
    m_status->setText(text);
    if (m_status->property("error").toBool() != error) {
        m_status->setProperty("error", error);
        m_status->style()->unpolish(m_status);
        m_status->style()->polish(m_status);
    }
}

bool RopeNoteEditor::saveDraft()
{
    m_delay.stop();
    const auto text = m_text->toPlainText();
    if (text.trimmed().isEmpty()) {
        if (m_original.text.isEmpty() && !restoreOriginal()) {
            return false;
        }
        status(m_original.text.isEmpty() ? tr("Empty notes are not saved")
                                         : tr("Enter text or cancel to keep the original."));
        return false;
    }
    if (text != m_saved) {
        RopeNote note = m_original;
        note.text = text;
        if (!RopeStore::instance().saveNote(note)) {
            status(tr("Could not save. Draft kept here. Click Done to retry."), true);
            return false;
        }
        m_saved = text;
    }
    status(tr("Saved on this device"));
    return true;
}

bool RopeNoteEditor::restoreOriginal()
{
    m_delay.stop();
    if (m_saved == m_original.text) {
        return true;
    }
    auto& store = RopeStore::instance();
    if (m_original.text.isEmpty() ? store.removeNote(m_original.id)
                                  : store.saveNote(m_original)) {
        m_saved = m_original.text;
        return true;
    }
    status(tr("Could not undo the save. Click Cancel to retry."), true);
    return false;
}

bool RopeNoteEditor::finish()
{
    if (m_original.text.isEmpty() && m_text->toPlainText().trimmed().isEmpty()) {
        reject();
        return !isVisible();
    }
    if (!saveDraft()) {
        return false;
    }
    accept();
    return true;
}

void RopeNoteEditor::reject()
{
    // Cancel also rolls back any saves made since the editor was opened.
    if (restoreOriginal()) {
        QDialog::reject();
    }
}

void RopeNoteEditor::closeEvent(QCloseEvent* event)
{
    // Window close saves; explicit Cancel and Escape discard this edit.
    event->setAccepted(finish());
}

void RopeNoteEditor::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && windowHandle() &&
        windowHandle()->startSystemMove()) {
        return;
    }
    QDialog::mousePressEvent(event);
}
