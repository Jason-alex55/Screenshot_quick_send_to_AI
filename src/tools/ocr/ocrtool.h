// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "tools/abstractactiontool.h"

#include <QVector>

namespace ocr {

// Makes sure the OCR text button is on the toolbar. Older profiles store their
// own button list, so without this the tool would exist in the code but never
// appear on screen.
void ensureOcrToolbarEntry(QVector<CaptureTool::Type>* buttons);

} // namespace ocr

// Toolbar entry for local OCR: clicking it recognises the text in the current
// selection and shows the recognised text in a panel on the right side of the
// overlay so it can be selected and copied.
class OcrTool : public AbstractActionTool
{
    Q_OBJECT
public:
    explicit OcrTool(QObject* parent = nullptr);

    bool closeOnButtonPressed() const override;
    QIcon icon(const QColor& background, bool inEditor) const override;
    QString name() const override;
    CaptureTool::Type type() const override;
    QString description() const override;
    CaptureTool* copy(QObject* parent) override;

public slots:
    void pressed(CaptureContext& context) override;
};
