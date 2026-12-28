// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "quickcommandeditor.h"
#include "prompteditor.h"
#include "utils/uitheme.h"

#include "ai/aiproviders.h"
#include "ai/quickcommands.h"
#include "utils/confighandler.h"

#include "utils/uicombobox.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QUuid>
#include <QVBoxLayout>

QuickCommandEditor::QuickCommandEditor(QWidget* parent)
  : QGroupBox(tr("Quick commands"), parent)
{
    auto* layout = new QVBoxLayout(this);
    m_list = new QListWidget(this);
    m_list->setObjectName("aiCommandList");
    m_list->setMinimumHeight(156);
    m_list->setUniformItemSizes(true);
    UiTheme::instance().bindStyle(m_list, QStringLiteral(
      "#aiCommandList{border:none;background:palette(alternate-base);border-radius:15px;padding:5px;}"
      "#aiCommandList::item{padding:7px 10px;border-radius:12px;}"
      "#aiCommandList::item:hover{background:palette(alternate-base);}"
      "#aiCommandList::item:selected{background:%TINT%;color:palette(text);}"));
    m_list->setTextElideMode(Qt::ElideRight);
    layout->addWidget(m_list);
    auto* buttons = new QHBoxLayout;
    auto add = [this, buttons](const QString& text, const QString& id) {
        auto* button = new QPushButton(text, this);
        button->setAutoDefault(false);
        button->setObjectName(id);
        buttons->addWidget(button);
        return button;
    };
    auto* create = add(tr("New command"), "aiNewCommand");
    create->setProperty("primary", true);
    m_edit = add(tr("Edit"), "aiEditCommand");
    m_remove = add(tr("Remove"), "aiRemoveCommand");
    buttons->addStretch();
    m_up = add(tr("Move up"), "aiMoveUp");
    m_down = add(tr("Move down"), "aiMoveDown");
    layout->addLayout(buttons);
    connect(create, &QPushButton::clicked, this, [this] { edit(true); });
    connect(m_edit, &QPushButton::clicked, this, [this] { edit(false); });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this] { edit(false); });
    connect(m_remove, &QPushButton::clicked, this, &QuickCommandEditor::removeSelected);
    connect(m_up, &QPushButton::clicked, this, [this] { moveSelected(-1); });
    connect(m_down, &QPushButton::clicked, this, [this] { moveSelected(1); });
    connect(m_list, &QListWidget::currentRowChanged, this, &QuickCommandEditor::updateActions);
    connect(ConfigHandler::getInstance(), &ConfigHandler::fileChanged,
            this, &QuickCommandEditor::reload);
    reload();
}

void QuickCommandEditor::reload()
{
    const int row = m_list->currentRow();
    m_list->clear();
    QHash<QString, QString> providers;
    for (const auto& spec : ai::allProviders()) {
        providers.insert(spec.id, spec.name);
    }
    for (const auto& cmd : ai::quickCommands()) {
        const auto& q = cmd.question;
        const auto target = q.providerId.isEmpty() ? tr("Default service")
                            : providers.value(q.providerId, tr("Service removed"));
        const QString policy = q.mode == ai::SendMode::Automatic ? tr("Automatic")
                               : q.mode == ai::SendMode::Manual ? tr("Manual")
                                                                : tr("Follow settings");
        auto* item = new QListWidgetItem(
          QStringLiteral("%1    ·    %2    ·    %3").arg(cmd.name, target, policy), m_list);
        item->setData(Qt::UserRole, cmd.id);
        item->setToolTip(q.prompt.toHtmlEscaped());
    }
    m_list->setCurrentRow(qMin(qMax(row, 0), m_list->count() - 1));
    updateActions();
}

void QuickCommandEditor::updateActions()
{
    const int row = m_list->currentRow();
    m_edit->setEnabled(row >= 0);
    m_remove->setEnabled(row >= 0);
    m_up->setEnabled(row > 0);
    m_down->setEnabled(row >= 0 && row + 1 < m_list->count());
}

void QuickCommandEditor::edit(bool create)
{
    auto commands = ai::quickCommands();
    const int row = m_list->currentRow();
    if (!create && (row < 0 || row >= commands.size())) {
        return;
    }
    auto cmd = create ? ai::QuickCommand{} : commands.at(row);
    QDialog dialog(this);
    dialog.setWindowTitle(create ? tr("New command") : tr("Edit command"));
    dialog.setObjectName("commandDialog");
    dialog.setMinimumWidth(448);
    UiTheme::instance().bindStyle(&dialog, QStringLiteral(
      "QDialog#commandDialog{background:palette(window);}"
      "#commandDialog QLabel{color:palette(text);font-size:10.5pt;}"
      "#aiCommandName{background:palette(base);color:palette(text);font-size:11pt;"
      "padding:6px 12px;border:1px solid palette(mid);border-radius:15px;}"
      "#aiCommandName:focus{border-color:palette(highlight);}"
      "QDialogButtonBox QPushButton{border:none;border-radius:16px;padding:7px 20px;"
      "min-height:18px;background:palette(base);color:palette(text);font-size:10.5pt;}"
      "QDialogButtonBox QPushButton:hover{background:%TINT%;}"
      "QDialogButtonBox QPushButton:focus{border:1px solid palette(highlight);}"
      "QDialogButtonBox QPushButton:default:enabled{background:palette(highlight);"
      "color:palette(highlighted-text);font-weight:600;}"
      "QDialogButtonBox QPushButton:disabled{color:palette(dark);background:palette(alternate-base);}"));
    auto* form = new QFormLayout(&dialog);
    form->setContentsMargins(20, 20, 20, 16);
    form->setVerticalSpacing(14);
    form->setHorizontalSpacing(14);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto* name = new QLineEdit(cmd.name);
    name->setObjectName("aiCommandName");
    name->setMaxLength(48);
    form->addRow(tr("Name"), name);
    auto* card = new PromptEditor(tr("Prompt"),
      tr("Describe how AI should respond to this screenshot."), 0, &dialog);
    auto* prompt = card->edit();
    prompt->setObjectName("aiCommandPrompt");
    card->setPrompt(cmd.question.prompt);
    form->addRow(card);
    auto* target = new UiComboBox;
    target->setObjectName("aiCommandTarget");
    target->addItem(tr("Default service"), QString());
    for (const auto& spec : ai::allProviders()) {
        target->addItem(spec.name, spec.id);
    }
    target->setPlaceholderText(tr("Service removed. Choose another."));
    target->setCurrentIndex(target->findData(cmd.question.providerId));
    form->addRow(tr("Service"), target);
    auto* mode = new UiComboBox;
    mode->setObjectName("aiCommandMode");
    mode->addItem(tr("Follow settings"), int(ai::SendMode::Inherit));
    mode->addItem(tr("Manual"), int(ai::SendMode::Manual));
    mode->addItem(tr("Automatic"), int(ai::SendMode::Automatic));
    mode->setCurrentIndex(mode->findData(int(cmd.question.mode)));
    form->addRow(tr("Send mode"), mode);
    auto* controls = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    controls->button(QDialogButtonBox::Save)->setText(tr("Save"));
    controls->button(QDialogButtonBox::Save)->setDefault(true);
    controls->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));
    form->addRow(controls);
    auto validate = [=] {
        controls->button(QDialogButtonBox::Save)->setEnabled(
          !name->text().trimmed().isEmpty() && !prompt->toPlainText().trimmed().isEmpty() &&
          target->currentIndex() >= 0);
    };
    connect(name, &QLineEdit::textChanged, &dialog, validate);
    connect(prompt, &QPlainTextEdit::textChanged, &dialog, validate);
    connect(target, &QComboBox::currentIndexChanged, &dialog, validate);
    connect(controls, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(controls, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    validate();
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    cmd.name = name->text().trimmed();
    cmd.question = { prompt->toPlainText().trimmed(), target->currentData().toString(),
                     static_cast<ai::SendMode>(mode->currentData().toInt()) };
    if (create) {
        cmd.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        commands.append(cmd);
    } else {
        commands[row] = cmd;
    }
    ai::saveQuickCommands(commands);
    reload();
    m_list->setCurrentRow(create ? m_list->count() - 1 : row);
}

void QuickCommandEditor::removeSelected()
{
    const int row = m_list->currentRow();
    auto commands = ai::quickCommands();
    if (row < 0 || row >= commands.size()) {
        return;
    }
    QMessageBox confirm(QMessageBox::Question, tr("Remove command"),
                        tr("Remove %1?").arg(commands[row].name),
                        QMessageBox::Yes | QMessageBox::No, this);
    confirm.setTextFormat(Qt::PlainText);
    confirm.button(QMessageBox::Yes)->setText(tr("Remove"));
    confirm.button(QMessageBox::No)->setText(tr("Cancel"));
    confirm.setDefaultButton(QMessageBox::No);
    if (confirm.exec() == QMessageBox::Yes) {
        commands.removeAt(row);
        ai::saveQuickCommands(commands);
        reload();
    }
}

void QuickCommandEditor::moveSelected(int delta)
{
    auto commands = ai::quickCommands();
    const int row = m_list->currentRow();
    if (row < 0 || row >= commands.size() || row + delta < 0 ||
        row + delta >= commands.size()) {
        return;
    }
    commands.move(row, row + delta);
    ai::saveQuickCommands(commands);
    reload();
    m_list->setCurrentRow(row + delta);
}
