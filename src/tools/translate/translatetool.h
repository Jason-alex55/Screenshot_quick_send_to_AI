// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "tools/abstractactiontool.h"

#include <QVector>

namespace translate {

// Makes sure the translate button is on the toolbar. Existing profiles store
// their own button list, so a tool added after the profile was written would
// exist in the code but never appear; the caller passes its list (nothing is
// written back) and can still hide the button from the settings page.
void ensureTranslationToolbarEntry(QVector<CaptureTool::Type>* buttons);

} // namespace translate

// Toolbar entry for local OCR + in-place translation. Clicking it starts OCR
// and translation for the current selection and draws the translation right
// on the capture overlay; nothing opens a separate window.
class TranslateTool : public AbstractActionTool
{
    Q_OBJECT
public:
    explicit TranslateTool(QObject* parent = nullptr);

    bool closeOnButtonPressed() const override;
    QIcon icon(const QColor& background, bool inEditor) const override;
    QString name() const override;
    CaptureTool::Type type() const override;
    QString description() const override;
    CaptureTool* copy(QObject* parent) override;

public slots:
    void pressed(CaptureContext& context) override;
};
