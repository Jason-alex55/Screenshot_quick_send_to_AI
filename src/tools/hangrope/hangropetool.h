// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "tools/abstractactiontool.h"

// The upward arrow on the capture toolbar: hand this shot to the rope at the
// top of the screen without going through the pinned window.
class HangRopeTool : public AbstractActionTool
{
    Q_OBJECT
public:
    explicit HangRopeTool(QObject* parent = nullptr);

    bool closeOnButtonPressed() const override;

    QIcon icon(const QColor& background, bool inEditor) const override;
    QString name() const override;
    QString description() const override;

    CaptureTool* copy(QObject* parent = nullptr) override;

protected:
    CaptureTool::Type type() const override;

public slots:
    void pressed(CaptureContext& context) override;
};
