// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include "tools/abstractactiontool.h"

#include <QVector>

namespace scroll {

// Makes sure the scroll-capture button is on the toolbar.
//
// The toolbar is a stored list of button types, so a tool added to the code after
// a profile was written would exist but never appear. Inserted next to the rope
// button (its closest neighbour), before "accept" if there is no rope, at the end
// otherwise. The caller passes its own list so nothing is written back to the
// config: the user can still remove the button in the settings.
void ensureToolbarEntry(QVector<CaptureTool::Type>* buttons);

} // namespace scroll

// Toolbar entry for scroll capture ("long screenshot"). It only asks the capture
// widget to hand the current selection over - the region, the frames, the
// stitching and the control bar all live in src/scroll/.
class ScrollTool : public AbstractActionTool
{
    Q_OBJECT
public:
    explicit ScrollTool(QObject* parent = nullptr);

    // The selection is fixed on the press: the overlay closes and the capture
    // continues in a session of its own.
    bool closeOnButtonPressed() const override;

    QIcon icon(const QColor& background, bool inEditor) const override;
    QString name() const override;
    CaptureTool::Type type() const override;
    QString description() const override;
    CaptureTool* copy(QObject* parent) override;

public slots:
    void pressed(CaptureContext& context) override;
};
