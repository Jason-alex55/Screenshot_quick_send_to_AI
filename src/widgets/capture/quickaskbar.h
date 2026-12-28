// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "ai/quickcommands.h"
#include "glasssurface.h"

class QComboBox;
class QPlainTextEdit;
class ButtonHandler;

class QuickAskBar : public GlassSurface
{
    Q_OBJECT
public:
    QuickAskBar(QWidget* parent, ButtonHandler* buttons);
    void place(const QRect& selection);
    void showCommands(QWidget* anchor);

signals:
    void ask(const ai::Question& question);
    // The user picked an AI in the target combo: remember it as the default
    // so later screenshots go there too.
    void defaultProviderRequested(const QString& providerId);

private:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void activate(const ai::Question& question);
    void submit();
    void resizeEditor();
    void loadTargets(const QString& providerId);

    ButtonHandler* m_buttons;
    QPlainTextEdit* m_text;
    QComboBox* m_target;
    QRect m_region;
    ai::SendMode m_mode = ai::SendMode::Inherit;
    bool m_expanded = false;
    bool m_enabled = false;
};
