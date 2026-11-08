// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2020 Yurii Puchkov at Namecheap & Contributors

#include "setshortcutwidget.h"
#include "utils/globalvalues.h"

#include <QIcon>
#include <QFont>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QPixmap>
#include <QTimer>

SetShortcutDialog::SetShortcutDialog(QDialog* parent,
                                     const QString& shortcutName)
  : QDialog(parent)
{
    setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);
    setWindowIcon(QIcon(GlobalValues::iconPath()));
    setWindowTitle(tr("Set Shortcut"));
    m_ks = QKeySequence();

    m_layout = new QVBoxLayout(this);
    m_layout->setAlignment(Qt::AlignHCenter);

    auto* infoTop = new QLabel(tr("Enter new shortcut to change "));
    infoTop->setMargin(10);
    infoTop->setAlignment(Qt::AlignCenter);
    m_layout->addWidget(infoTop);

    auto* infoIcon = new QLabel();
    infoIcon->setAlignment(Qt::AlignCenter);
    infoIcon->setPixmap(QPixmap(":/img/app/keyboard.svg"));
    m_layout->addWidget(infoIcon);

    m_layout->addWidget(infoIcon);

    // Live preview of what is being recorded, so the user can see the
    // combination instead of guessing whether it was accepted.
    m_preview = new QLabel(this);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setTextInteractionFlags(Qt::NoTextInteraction);
    QFont previewFont = m_preview->font();
    previewFont.setPointSize(previewFont.pointSize() + 4);
    previewFont.setBold(true);
    m_preview->setFont(previewFont);
    m_layout->addWidget(m_preview);
    updatePreview();

    auto* hint = new QLabel(
      tr("Hold the modifier keys (Ctrl / Alt / Shift / Win) and press one more "
         "key, for example Alt and then B. The combination is registered when "
         "you release that key."),
      this);
    hint->setAlignment(Qt::AlignCenter);
    hint->setWordWrap(true);
    m_layout->addWidget(hint);

    QString msg = "";
#if defined(Q_OS_MACOS)
    msg = tr(
      "Press Esc to cancel or ⌘+Backspace to disable the keyboard shortcut.");
#else
    msg =
      tr("Press Esc to cancel or Backspace to disable the keyboard shortcut.");
#endif

    if (shortcutName == "TAKE_SCREENSHOT") {
#if defined(Q_OS_MACOS)
        msg +=
          "\n" + tr("Flameshot must be restarted for changes to take effect.");
#else
        msg += "\n" +
               tr("The new shortcut works immediately, no restart needed.");
#endif
    } else if (shortcutName == "SCREENSHOT_HISTORY") {
        msg +=
          "\n" + tr("Flameshot must be restarted for changes to take effect.");
    }

    auto* infoBottom = new QLabel(msg);
    infoBottom->setMargin(10);
    infoBottom->setAlignment(Qt::AlignCenter);
    m_layout->addWidget(infoBottom);

    setMinimumWidth(460);

    // 0ms Delay: Event loop waits until after show(); widget fully initialized
    QTimer::singleShot(0, this, &SetShortcutDialog::startCapture);
}

void SetShortcutDialog::startCapture()
{
    grabKeyboard(); // Call AFTER show()!
    setFocus();
}

const QKeySequence& SetShortcutDialog::shortcut()
{
    return m_ks;
}

// Modifier-only keys never make a shortcut by themselves; they are reported so
// the preview can show "Ctrl+Alt+..." while the user is still holding them.
static bool isModifierKey(int key)
{
    switch (key) {
        case Qt::Key_Shift:
        case Qt::Key_Control:
        case Qt::Key_Alt:
        case Qt::Key_Meta:
        case Qt::Key_AltGr:
        case Qt::Key_Super_L:
        case Qt::Key_Super_R:
        case Qt::Key_Hyper_L:
        case Qt::Key_Hyper_R:
        case Qt::Key_CapsLock:
        case Qt::Key_NumLock:
        case Qt::Key_ScrollLock:
            return true;
        default:
            return false;
    }
}

void SetShortcutDialog::updatePreview()
{
    if (m_preview == nullptr) {
        return;
    }
    const QString text = m_ks.toString();
    m_preview->setText(text.isEmpty() ? tr("Waiting for a key...") : text);
}

void SetShortcutDialog::keyPressEvent(QKeyEvent* ke)
{
    const int key = ke->key();
    if (key == Qt::Key_Escape) {
        m_ks = QKeySequence(Qt::Key_Escape);
        return;
    }
    if (isModifierKey(key)) {
        // Show the modifiers held so far, but do not commit anything: the real
        // key is still coming.
        QString held;
        const auto mods = ke->modifiers();
        if (mods & Qt::ControlModifier) {
            held += QStringLiteral("Ctrl+");
        }
        if (mods & Qt::AltModifier) {
            held += QStringLiteral("Alt+");
        }
        if (mods & Qt::ShiftModifier) {
            held += QStringLiteral("Shift+");
        }
        if (mods & Qt::MetaModifier) {
            held += QStringLiteral("Meta+");
        }
        m_preview->setText(held.isEmpty() ? tr("Waiting for a key...") : held);
        return;
    }

    // Build the sequence from the modifiers that are actually down right now.
    // (The old code appended to a member string, so every extra key press
    // duplicated the prefixes: "Alt+Alt+b".)
    const auto mods = ke->modifiers() & ~Qt::KeypadModifier;
    m_ks = QKeySequence(static_cast<int>(mods) | key);
    m_gotKey = true;
    updatePreview();
}

void SetShortcutDialog::keyReleaseEvent(QKeyEvent* event)
{
    Q_UNUSED(event)
    if (m_ks == QKeySequence(Qt::Key_Escape)) {
        reject();
        return;
    }
    // Releasing a modifier alone is not a decision - wait for a real key.
    if (!m_gotKey) {
        return;
    }
    accept();
}

void SetShortcutDialog::accept()
{
    releaseKeyboard();
    QDialog::accept();
}

void SetShortcutDialog::reject()
{
    releaseKeyboard();
    QDialog::reject();
}
