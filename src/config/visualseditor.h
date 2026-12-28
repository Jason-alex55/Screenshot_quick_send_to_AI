// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include <QComboBox>
#include <QWidget>

class QButtonGroup;
class ExtendedSlider;
class QVBoxLayout;
class ButtonListView;
class UIcolorEditor;
class ColorPickerEditor;

class VisualsEditor : public QWidget
{
    Q_OBJECT
public:
    explicit VisualsEditor(QWidget* parent = nullptr);

    UIcolorEditor* colorEditor() const { return m_colorEditor; }

public slots:
    void updateComponents();

private:
    QVBoxLayout* m_layout;

    UIcolorEditor* m_colorEditor = nullptr;
    ColorPickerEditor* m_colorpickerEditor = nullptr;

    ButtonListView* m_buttonList;
    ExtendedSlider* m_opacitySlider;

    QButtonGroup* m_theme;
    QComboBox* m_selectTranslation;

    void initWidgets();
    void initOpacitySlider();
    void initTranslations();
};
