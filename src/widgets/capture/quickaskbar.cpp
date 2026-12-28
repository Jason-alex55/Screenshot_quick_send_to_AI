// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "quickaskbar.h"
#include "buttonhandler.h"
#include "ai/aiproviders.h"
#include "config/quickcommandeditor.h"
#include "utils/confighandler.h"
#include "utils/uicombobox.h"
#include "utils/uitheme.h"
#include "utils/pathinfo.h"

#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QIcon>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QTextBlock>
#include <QTextLayout>
#include <QToolTip>
#include <QVBoxLayout>
#include <functional>

namespace {
class SendButton final : public QPushButton
{
public:
    SendButton()
    {
        connect(this, &QPushButton::pressed, this, [this] {
            UiTheme::transition(m_press, m_press.currentValue().toReal(), 1, 75);
        });
        connect(this, &QPushButton::released, this, [this] {
            UiTheme::transition(m_press, m_press.currentValue().toReal(), 0, 185, true);
        });
        connect(&m_press, &QVariantAnimation::valueChanged, this, [this] { update(); });
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const auto& theme = UiTheme::instance();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(width() / 2., height() / 2.);
        const auto scale = 1. - m_press.currentValue().toReal() * .12;
        p.scale(scale, scale);
        p.setBrush(UiTheme::blend(theme.main, theme.onMain, underMouse() ? .07 : 0));
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(), 17, 17);
        p.setPen(QPen(theme.onMain, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(0, -7, 0, 7);
        p.drawPolyline(QPolygonF{ { -6, -1 }, { 0, -7 }, { 6, -1 } });
    }

private:
    QVariantAnimation m_press;
};

class QuestionEdit final : public QPlainTextEdit
{
public:
    std::function<void()> submit;
protected:
    bool event(QEvent* event) override
    {
        // Keep editor shortcuts (including Enter, digits and Ctrl+Z) away
        // from the screenshot shortcuts. Escape stays with the capture.
        if (event->type() == QEvent::ShortcutOverride &&
            static_cast<QKeyEvent*>(event)->key() != Qt::Key_Escape) {
            event->accept();
            return true;
        }
        return QPlainTextEdit::event(event);
    }

    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
            if (!textCursor().block().layout()->preeditAreaText().isEmpty()) {
                e->accept();
                return;
            }
            if (!e->modifiers().testFlag(Qt::ShiftModifier)) {
                if (!e->isAutoRepeat()) {
                    submit();
                }
                return;
            }
        }
        QPlainTextEdit::keyPressEvent(e);
    }
};
}

QuickAskBar::QuickAskBar(QWidget* parent, ButtonHandler* buttons)
  : GlassSurface(parent)
  , m_buttons(buttons)
{
    ConfigHandler config;
    m_enabled = config.aiQuickInput();
    setObjectName("aiQuickBar");
    setAttribute(Qt::WA_NoMousePropagation);
    setCursor(Qt::ArrowCursor);
    hide();

    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(10, 9, 10, 9);
    row->setSpacing(6);
    auto* chat = new QPushButton(this);
    chat->setObjectName("aiCommandsButton");
    chat->setFixedSize(34, 34);
    chat->setIconSize(QSize(19, 20));
    chat->setFocusPolicy(Qt::NoFocus);
    chat->setCursor(Qt::PointingHandCursor);
    chat->setToolTip(tr("Quick commands"));
    chat->setAccessibleName(chat->toolTip());
    connect(chat, &QPushButton::clicked, this, [this, chat] { showCommands(chat); });
    auto paintChat = [chat] {
        QPixmap icon(38, 40);
        icon.setDevicePixelRatio(2.);
        icon.fill(Qt::transparent);
        QPainter p(&icon);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(UiTheme::instance().accent, 1.65, Qt::SolidLine,
                      Qt::RoundCap, Qt::RoundJoin));
        QPainterPath bubble;
        bubble.moveTo(5, 14);
        bubble.lineTo(3, 17);
        bubble.lineTo(9, 14);
        bubble.lineTo(13, 14);
        bubble.quadTo(18, 14, 18, 9);
        bubble.lineTo(18, 8);
        bubble.quadTo(18, 3, 13, 3);
        bubble.lineTo(6, 3);
        bubble.quadTo(1, 3, 1, 8);
        bubble.lineTo(1, 9);
        bubble.quadTo(1, 13, 5, 14);
        p.drawPath(bubble);
        p.drawLine(6, 8, 13, 8);
        p.end();
        chat->setIcon(QIcon(icon));
    };
    connect(&UiTheme::instance(), &UiTheme::changed, chat, paintChat);
    paintChat();
    row->addWidget(chat);
    auto* edit = new QuestionEdit;
    m_text = edit;
    edit->setObjectName("aiQuestion");
    edit->setPlaceholderText(tr("Ask about this screenshot…"));
    edit->setToolTip(tr("Enter to ask, Shift+Enter for a new line"));
    edit->setTabChangesFocus(true);
    edit->setFocusPolicy(Qt::ClickFocus);
    edit->setFrameShape(QFrame::NoFrame);
    edit->document()->setDocumentMargin(5);
    edit->installEventFilter(this);
    edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    edit->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    edit->submit = [this] { submit(); };
    row->addWidget(edit, 1);

    m_target = new UiComboBox;
    m_target->setObjectName("aiQuestionTarget");
    m_target->setToolTip(tr("Choose the AI; the next screenshot keeps this choice"));
    m_target->setFocusPolicy(Qt::ClickFocus);
    m_target->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_target->setMinimumWidth(88);
    m_target->setMaximumWidth(128);
    row->addWidget(m_target);
    loadTargets({});
    connect(m_target, &QComboBox::activated, this, [this] {
        const auto id = m_target->currentData().toString();
        if (!id.isEmpty()) {
            // Remember only the question-box choice. The AI window's tab
            // order and its leftmost send target stay untouched.
            ConfigHandler().setQuickAskAiProvider(id);
        }
        m_text->setFocus(Qt::OtherFocusReason);
    });

    auto* send = new SendButton;
    send->setObjectName("aiAsk");
    send->setFocusPolicy(Qt::NoFocus);
    send->setFixedSize(34, 34);
    send->setCursor(Qt::PointingHandCursor);
    send->setToolTip(tr("Ask with screenshot"));
    send->setAccessibleName(send->toolTip());
    row->addWidget(send);
    connect(send, &QPushButton::clicked, this, &QuickAskBar::submit);
    UiTheme::instance().bindStyle(this, QStringLiteral(
      "#aiCommandsButton{background:transparent;border:none;border-radius:17px;padding:0;}"
      "#aiCommandsButton:hover{background:palette(alternate-base);}"
      "#aiCommandsButton:pressed{background:%TINT%;}"
      "#aiQuestion{background:transparent;color:palette(text);border:none;font-size:11pt;}"
      "#aiQuestion QScrollBar:vertical{background:transparent;width:5px;}"
      "#aiQuestion QScrollBar::handle:vertical{background:palette(dark);border-radius:2px;min-height:18px;}"
      "#aiQuestion QScrollBar::add-line:vertical,#aiQuestion QScrollBar::sub-line:vertical{height:0;}"));
    connect(edit, &QPlainTextEdit::textChanged, this, &QuickAskBar::resizeEditor);
    resizeEditor();
}

bool QuickAskBar::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_text && (event->type() == QEvent::FocusIn ||
                              event->type() == QEvent::FocusOut)) {
        setEmphasis(event->type() == QEvent::FocusIn);
    }
    return GlassSurface::eventFilter(watched, event);
}

void QuickAskBar::loadTargets(const QString& providerId)
{
    m_target->clear();
    for (const auto& spec : ai::allProviders()) {
        m_target->addItem(spec.name, spec.id);
    }
    m_target->setPlaceholderText(tr("Choose AI"));
    // A concrete provider means a command preset chose it. Otherwise show the
    // choice remembered from the previous screenshot, falling back to the AI
    // window's default until the dropdown has ever been used.
    QString wanted = providerId;
    if (wanted.isEmpty()) {
        wanted = ConfigHandler().quickAskAiProvider();
    }
    if (wanted.isEmpty()) {
        wanted = ConfigHandler().defaultAiProvider();
    }
    int index = m_target->findData(wanted);
    if (index < 0) {
        index = m_target->findData(ConfigHandler().defaultAiProvider());
    }
    if (index < 0 && m_target->count() > 0) {
        index = 0;
    }
    m_target->setCurrentIndex(index);
}

void QuickAskBar::resizeEditor()
{
    const int lines = qBound(1, m_text->document()->lineCount(), 3);
    const auto metrics = m_text->fontMetrics();
    const auto count = m_text->document()->lineCount();
    m_text->setVerticalScrollBarPolicy(count > 3 ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    const auto lineHeight = qMax(metrics.height(), metrics.lineSpacing());
    m_text->setFixedHeight(qMax(32, lines * lineHeight + 14));
    if (isVisible()) {
        place(m_region);
    }
}

void QuickAskBar::place(const QRect& selection)
{
    m_region = selection;
    if ((!m_enabled && !m_expanded) || selection.isEmpty()) {
        hide();
        return;
    }
    const QRect area = m_buttons->screenArea(selection).adjusted(8, 8, -8, -8);
    const QRegion tools = m_buttons->toolRegion();
    const int w = qMin(qBound(420, tools.boundingRect().width(), 510), area.width());
    const int h = qMax(34, m_text->height()) + 18;
    if (w < 228 || area.height() < h) {
        hide();
        return;
    }
    const int x = qBound(area.left(), selection.center().x() - w / 2,
                         area.right() - w + 1);
    const auto bounds = tools.boundingRect().united(selection);
    const int y = qBound(area.top(), selection.center().y() - h / 2,
                         area.bottom() - h + 1);
    const QList<QPoint> candidates = {
        { x, bounds.bottom() + 10 }, { x, bounds.top() - h - 10 },
        { x, selection.bottom() + 12 }, { x, selection.top() - h - 12 },
        { bounds.right() + 10, y }, { bounds.left() - w - 10, y }
    };
    for (auto point : candidates) {
        const QRect rect(point, QSize(w, h));
        if (area.contains(rect) && !tools.intersects(rect) &&
            !selection.intersects(rect)) {
            setGeometry(rect);
            show();
            raise();
            return;
        }
    }
    // For a full-screen selection the user can explicitly open the editor.
    // It is a child widget, never part of editedSelectionImage().
    if (m_expanded || m_text->hasFocus()) {
        int top = area.top() + 8;
        if (tools.intersects(QRect(x, top, w, h))) {
            top = area.bottom() - h - 8;
        }
        setGeometry(x, top, w, h);
        show();
        raise();
    } else {
        hide();
    }
}

void QuickAskBar::activate(const ai::Question& question)
{
    m_expanded = true;
    loadTargets(question.providerId);
    m_text->setPlainText(question.prompt);
    m_mode = question.mode;
    m_text->moveCursor(QTextCursor::End);
    place(m_region);
    m_text->setFocus(Qt::OtherFocusReason);
    if (m_target->currentIndex() < 0) {
        QToolTip::showText(m_target->mapToGlobal(QPoint()), tr("Choose an available AI service."), m_target);
    }
}

void QuickAskBar::submit()
{
    if (!isVisible()) {
        return;
    }
    const auto id = m_target->currentData().toString();
    const auto providers = ai::allProviders();
    bool available = false;
    for (const auto& spec : providers) {
        available |= spec.id == id && !id.isEmpty();
    }
    if (!available) {
        // An unset combo also returns an empty ID. It must not keep a removed
        // site selected on the next Enter after that site was deleted.
        if (!id.isEmpty()) {
            loadTargets(id);
        }
        QToolTip::showText(m_target->mapToGlobal(QPoint()), tr("Choose an available AI service."), m_target);
        return;
    }
    const auto prompt = m_text->toPlainText();
    emit ask({ prompt, id, prompt.trimmed().isEmpty() ? ai::SendMode::Inherit : m_mode });
}

void QuickAskBar::showCommands(QWidget* anchor)
{
    auto* menu = new QMenu(this);
    menu->setObjectName("aiCommandsMenu");
    UiTheme::instance().bindMenu(menu);
    menu->setMinimumWidth(190);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto path = UiTheme::instance().dark ? PathInfo::whiteIconPath() : PathInfo::blackIconPath();
    for (const auto& command : ai::quickCommands()) {
        auto* action = menu->addAction(QString(command.name).replace("&", "&&"));
        action->setData(command.id);
        connect(action, &QAction::triggered, this,
                [this, command] { activate(command.question); });
    }
    menu->addSeparator();
    menu->addAction(QIcon(path + "config.svg"), tr("Manage commands…"), this, [this] {
        auto* dialog = new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle(tr("Manage commands"));
        auto* layout = new QVBoxLayout(dialog);
        layout->addWidget(new QuickCommandEditor(dialog));
        auto* close = new QDialogButtonBox(QDialogButtonBox::Close);
        close->button(QDialogButtonBox::Close)->setText(tr("Close"));
        layout->addWidget(close);
        connect(close, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        dialog->open();
    });
    // A second click on the trigger should dismiss the popup, not reopen it.
    connect(menu, &QMenu::aboutToHide, anchor, [menu, anchor] {
        if (anchor->rect().contains(anchor->mapFromGlobal(QCursor::pos()))) {
            menu->setAttribute(Qt::WA_NoMouseReplay);
        }
    });
    const auto top = anchor->mapToGlobal(QPoint());
    auto pos = top + QPoint(0, anchor->height() + 4);
    const auto area = anchor->screen()->availableGeometry();
    const int height = menu->sizeHint().height();
    if (pos.y() + height > area.bottom() + 1 && top.y() - height - 4 >= area.top()) {
        pos.setY(top.y() - height - 4);
    }
    menu->popup(pos);
}
