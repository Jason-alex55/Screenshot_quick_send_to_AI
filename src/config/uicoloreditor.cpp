// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "uicoloreditor.h"
#include "config/clickablelabel.h"
#include "utils/confighandler.h"
#include "utils/globalvalues.h"

#include <QApplication>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMap>
#include <QPushButton>
#include <QSpacerItem>
#include <QVBoxLayout>

namespace {

// Main colour first, contrast colour second. Nine of these come straight from
// the user; the two ambiguous entries were resolved as noted.
struct PresetPair
{
    const char* main;
    const char* contrast;
};

// clang-format off
const PresetPair kPresetPairs[] = {
    { "#D63B74", "#1C1C1C" }, // rose + charcoal ("炭黑")
    { "#8FC43B", "#5D55A1" },
    { "#FF7045", "#00A9A9" },
    { "#680DAE", "#F6F1E0" }, // the brief said #F6FEL0, read as a cream
    { "#B3D7ED", "#643521" },
    { "#555D50", "#F4C2C3" },
    { "#FE8B43", "#1ABFD5" },
    { "#0A0C0F", "#C88FFE" },
    { "#E3ADBF", "#43454A" },
    { "#000000", "#50C4D3" },
    { "#6F3B57", "#11599D" },
    { "#012DA6", "#FBD53C" },
};
// clang-format on

} // namespace

UIcolorEditor::UIcolorEditor(QWidget* parent)
  : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_hLayout = new QHBoxLayout;
    m_vLayout = new QVBoxLayout;

    const int space = QFontMetrics(qApp->font()).lineSpacing();
    m_hLayout->addItem(new QSpacerItem(space, space, QSizePolicy::Expanding));
    m_vLayout->setAlignment(Qt::AlignVCenter);

    initHexColorInput();
    initButtons();
    initPresetPairs();
    initColorWheel();

    m_vLayout->addSpacing(space);
    m_hLayout->addSpacing(35);
    m_hLayout->addLayout(m_vLayout);
    m_hLayout->addItem(new QSpacerItem(space, space, QSizePolicy::Expanding));
    setLayout(m_hLayout);
    updateComponents();
}

void UIcolorEditor::updateComponents()
{
    ConfigHandler config;
    m_uiColor = config.uiColor();
    m_contrastColor = config.contrastUiColor();
    m_buttonContrast->setColor(m_contrastColor);
    m_buttonMainColor->setColor(m_uiColor);
    if (m_lastButtonPressed == m_buttonMainColor) {
        m_colorWheel->setColor(m_uiColor);
    } else {
        m_colorWheel->setColor(m_contrastColor);
    }
}

// updateUIcolor updates the appearance of the buttons
void UIcolorEditor::updateUIcolor()
{
    ConfigHandler config;
    if (m_lastButtonPressed == m_buttonMainColor) {
        config.setUiColor(m_uiColor);
    } else {
        config.setContrastUiColor(m_contrastColor);
    }
    emit colorsChanged();
}

// updateLocalColor updates the local button
void UIcolorEditor::updateLocalColor(const QColor c)
{
    if (m_lastButtonPressed == m_buttonMainColor) {
        m_uiColor = c;
    } else {
        m_contrastColor = c;
    }
    m_lastButtonPressed->setColor(c);
    m_hexColorEdit->setText(c.name());
}

void UIcolorEditor::changeInputColor(const QString& hexColor)
{
    if (hexColor.contains(QRegularExpression("^#[0-9A-Fa-f]{6}$"))) {
        QColor color(hexColor);
        if (color.isValid()) {
            m_colorWheel->setColor(color);
            updateLocalColor(color);
            updateUIcolor();
        }
    }
}

void UIcolorEditor::initColorWheel()
{
    m_colorWheel = new color_widgets::ColorWheel(this);
    connect(m_colorWheel,
            &color_widgets::ColorWheel::colorSelected,
            this,
            &UIcolorEditor::updateUIcolor);
    connect(m_colorWheel,
            &color_widgets::ColorWheel::colorChanged,
            this,
            &UIcolorEditor::updateLocalColor);

    const int size = GlobalValues::buttonBaseSize() * 3;
    m_colorWheel->setMinimumSize(size, size);
    m_colorWheel->setMaximumSize(size * 2, size * 2);
    m_colorWheel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_colorWheel->setToolTip(tr("Change the color moving the selectors and see"
                                " the changes in the preview buttons."));

    m_hLayout->addWidget(m_colorWheel);
}

void UIcolorEditor::initButtons()
{
    const int extraSize = GlobalValues::buttonBaseSize() / 3;
    int frameSize = GlobalValues::buttonBaseSize() + extraSize;

    auto* pair = new QHBoxLayout;
    m_vLayout->addLayout(pair);

    auto* frame = new QWidget(this);
    frame->setFixedSize(frameSize, frameSize);

    m_buttonMainColor = new CaptureToolButton(m_buttonIconType, frame);
    m_buttonMainColor->move(m_buttonMainColor->x() + extraSize / 2,
                            m_buttonMainColor->y() + extraSize / 2);
    auto* h1 = new QHBoxLayout();
    h1->addWidget(frame);
    m_labelMain = new ClickableLabel(tr("Main Color"), this);
    h1->addWidget(m_labelMain);
    pair->addLayout(h1);

    m_buttonMainColor->setToolTip(tr("Click on this button to set the edition"
                                     " mode of the main color."));

    auto* frame2 = new QWidget(this);
    m_buttonContrast = new CaptureToolButton(m_buttonIconType, frame2);
    m_buttonContrast->move(m_buttonContrast->x() + extraSize / 2,
                           m_buttonContrast->y() + extraSize / 2);

    auto* h2 = new QHBoxLayout();
    h2->addWidget(frame2);
    frame2->setFixedSize(frameSize, frameSize);
    m_labelContrast = new ClickableLabel(tr("Contrast Color"), this);
    m_labelContrast->setStyleSheet(QStringLiteral("color: palette(dark)"));
    h2->addWidget(m_labelContrast);
    pair->addLayout(h2);

    m_buttonContrast->setToolTip(tr("Click on this button to set the edition"
                                    " mode of the contrast color."));

    connect(m_buttonMainColor,
            &CaptureToolButton::pressedButtonLeftClick,
            this,
            &UIcolorEditor::changeLastButton);
    connect(m_buttonContrast,
            &CaptureToolButton::pressedButtonLeftClick,
            this,
            &UIcolorEditor::changeLastButton);
    // clicking the labels changes the button too
    connect(m_labelMain, &ClickableLabel::clicked, this, [this] {
        changeLastButton(m_buttonMainColor);
    });
    connect(m_labelContrast, &ClickableLabel::clicked, this, [this] {
        changeLastButton(m_buttonContrast);
    });
    m_lastButtonPressed = m_buttonMainColor;
}
void UIcolorEditor::initHexColorInput()
{
    m_hexColorEdit = new QLineEdit(this);
    m_hexColorLabel = new QLabel(this);
    m_hexColorLabel->setText(tr("Hex for Main Color"));
    m_hexColorEdit->setSizePolicy(
      QSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed));
    connect(m_hexColorEdit,
            &QLineEdit::textChanged,
            this,
            &UIcolorEditor::changeInputColor);
    QRegularExpression rgbRegex("^#[0-9A-Fa-f]{6}$");
    QRegularExpressionValidator* validator =
      new QRegularExpressionValidator(rgbRegex, m_hexColorEdit);
    m_hexColorEdit->setValidator(validator);
    m_hexColorEdit->setMaxLength(7);
    m_hexColorEdit->setMinimumWidth(112);
    auto* hex = new QHBoxLayout;
    hex->addWidget(m_hexColorLabel, 1);
    hex->addWidget(m_hexColorEdit);
    m_vLayout->addLayout(hex);
}
// visual update for the selected button
void UIcolorEditor::changeLastButton(CaptureToolButton* b)
{
    if (m_lastButtonPressed != b) {
        m_lastButtonPressed = b;

        QString offStyle(QStringLiteral("QLabel { color: palette(dark); }"));

        if (b == m_buttonMainColor) {
            m_colorWheel->setColor(m_uiColor);
            m_labelContrast->setStyleSheet(offStyle);
            m_labelMain->setStyleSheet(styleSheet());
            m_hexColorLabel->setText(tr("Hex for Main Color"));
        } else {
            m_colorWheel->setColor(m_contrastColor);
            m_labelContrast->setStyleSheet(styleSheet());
            m_labelMain->setStyleSheet(offStyle);
            m_hexColorLabel->setText(tr("Hex for Contrast Color"));
        }
    }
}

void UIcolorEditor::initPresetPairs()
{
    m_vLayout->addWidget(new QLabel(tr("Preset color pairs"), this));

    auto* grid = new QGridLayout();
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(8);

    int index = 0;
    for (const PresetPair& pair : kPresetPairs) {
        const QString main = QString::fromLatin1(pair.main);
        const QString contrast = QString::fromLatin1(pair.contrast);

        auto* chip = new QPushButton(this);
        chip->setObjectName("palettePreset");
        chip->setFixedSize(62, 28);
        chip->setAccessibleName(main + QStringLiteral(" / ") + contrast);
        chip->setCursor(Qt::PointingHandCursor);
        chip->setToolTip(QStringLiteral("%1 / %2").arg(main, contrast));
        // One button, two halves: the swatch literally is the pair that gets
        // applied, so the user never has to map two hex codes onto two rows.
        chip->setStyleSheet(
          QStringLiteral(
            "QPushButton{border:1px solid rgba(0,0,0,40);border-radius:14px;"
            "background:qlineargradient(x1:0.25,y1:0,x2:0.75,y2:1,"
            "stop:0 %1,stop:0.499 %1,stop:0.501 %2,stop:1 %2);}"
            "QPushButton:hover,QPushButton:focus{border:2px solid palette(text);}")
            .arg(main, contrast));
        connect(chip, &QPushButton::clicked, this, [this, main, contrast]() {
            ConfigHandler config;
            config.setUiColor(QColor(main));
            config.setContrastUiColor(QColor(contrast));
            m_uiColor = QColor(main);
            m_contrastColor = QColor(contrast);
            updateComponents();
            const QColor active = (m_lastButtonPressed == m_buttonMainColor)
                                    ? m_uiColor
                                    : m_contrastColor;
            m_hexColorEdit->setText(active.name());
            emit colorsChanged();
        });

        grid->addWidget(chip, index / 4, index % 4);
        ++index;
    }
    m_vLayout->addLayout(grid);
}

