// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "visualseditor.h"
#include "config/buttonlistview.h"
#include "config/colorpickereditor.h"
#include "config/extendedslider.h"
#include "config/uicoloreditor.h"
#include "utils/confighandler.h"

#include <QDirIterator>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>

VisualsEditor::VisualsEditor(QWidget* parent)
  : QWidget(parent)
{
    m_layout = new QVBoxLayout();
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);
    setLayout(m_layout);
    initWidgets();
}

void VisualsEditor::updateComponents()
{
    m_buttonList->updateComponents();
    // updateComponents only rebuilds rows when the order/ticks changed, so the
    // colour preview of the icons needs its own refresh.
    m_buttonList->refreshIcons();
    m_colorEditor->updateComponents();
    if (m_fontSizeBox != nullptr) {
        const QSignalBlocker blocker(m_fontSizeBox);
        const int index =
          m_fontSizeBox->findData(ConfigHandler().settingsFontSize());
        m_fontSizeBox->setCurrentIndex(index >= 0 ? index : 1);
    }
    int opacity = ConfigHandler().contrastOpacity();
    m_opacitySlider->setMapedValue(0, opacity, 255);
}

void VisualsEditor::initFontSize()
{
    auto* box = new QGroupBox(tr("设置界面字体大小"), this);
    auto* boxLayout = new QVBoxLayout(box);

    auto* row = new QHBoxLayout();
    auto* caption = new QLabel(tr("字体大小"), box);
    m_fontSizeBox = new QComboBox(box);
    m_fontSizeBox->setObjectName(QStringLiteral("settingsFontSize"));
    m_fontSizeBox->addItem(tr("标准"), QStringLiteral("standard"));
    m_fontSizeBox->addItem(tr("较大（默认）"), QStringLiteral("large"));
    m_fontSizeBox->addItem(tr("大"), QStringLiteral("xlarge"));
    m_fontSizeBox->addItem(tr("特大"), QStringLiteral("xxlarge"));
    const int index = m_fontSizeBox->findData(ConfigHandler().settingsFontSize());
    m_fontSizeBox->setCurrentIndex(index >= 0 ? index : 1);
    row->addWidget(caption);
    row->addWidget(m_fontSizeBox, 1);
    boxLayout->addLayout(row);

    auto* hint = new QLabel(tr("只改变设置窗口里的文字大小，立即生效。"), box);
    hint->setWordWrap(true);
    boxLayout->addWidget(hint);
    m_layout->addWidget(box);

    connect(m_fontSizeBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            [this](int) {
                ConfigHandler().setSettingsFontSize(
                  m_fontSizeBox->currentData().toString());
                emit settingsFontChanged();
            });
}

void VisualsEditor::initOpacitySlider()
{
    auto* box = new QGroupBox(tr("Area outside the selection"), this);
    auto* boxLayout = new QVBoxLayout(box);

    m_opacitySlider = new ExtendedSlider(box);
    m_opacitySlider->setFocusPolicy(Qt::NoFocus);
    m_opacitySlider->setOrientation(Qt::Horizontal);
    m_opacitySlider->setRange(0, 100);
    auto* localLayout = new QHBoxLayout();
    localLayout->addWidget(new QLabel(QStringLiteral("0%"), box));
    localLayout->addWidget(m_opacitySlider);
    localLayout->addWidget(new QLabel(QStringLiteral("100%"), box));

    auto* label = new QLabel(box);
    QString labelMsg = tr("Opacity of area outside selection:") + " %1%";
    ExtendedSlider* opacitySlider = m_opacitySlider;
    connect(m_opacitySlider,
            &ExtendedSlider::valueChanged,
            this,
            [labelMsg, label, opacitySlider](int val) {
                label->setText(labelMsg.arg(val));
                ConfigHandler().setContrastOpacity(
                  opacitySlider->mappedValue(0, 255));
            });
    boxLayout->addWidget(label);
    boxLayout->addLayout(localLayout);
    m_layout->addWidget(box);

    int opacity = ConfigHandler().contrastOpacity();
    m_opacitySlider->setMapedValue(0, opacity, 255);
}

void VisualsEditor::initWidgets()
{
    initFontSize();
    initTranslations();

    // Toolbar buttons comes straight after Language: the list is long, and it
    // is what most people open this page for.
    auto* boxButtons = new QGroupBox(tr("Toolbar buttons"), this);
    auto* listLayout = new QVBoxLayout(boxButtons);
    m_buttonList = new ButtonListView(boxButtons);
    m_layout->addWidget(boxButtons);
    listLayout->addWidget(m_buttonList);

    auto* setAllButtons = new QPushButton(tr("Select All"), boxButtons);
    setAllButtons->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    connect(setAllButtons,
            &QPushButton::clicked,
            m_buttonList,
            &ButtonListView::selectAll);
    auto* selectAllRow = new QHBoxLayout();
    selectAllRow->addWidget(setAllButtons);
    selectAllRow->addStretch();
    listLayout->addLayout(selectAllRow);

    // AIShot: tell the user the rows can be dragged, and that the row order is
    // what the capture toolbar uses.
    auto* orderHint = new QLabel(
      tr("Drag an entry up or down to change the order of the buttons in the "
         "capture toolbar."));
    orderHint->setWordWrap(true);
    listLayout->addWidget(orderHint);

    auto* colourBox = new QGroupBox(tr("Colours"), this);
    auto* colourLayout = new QVBoxLayout(colourBox);
    colourLayout->setContentsMargins(0, 6, 0, 0);
    m_colorEditor = new UIcolorEditor(colourBox);
    colourLayout->addWidget(m_colorEditor);
    m_layout->addWidget(colourBox);

    auto* pickerBox = new QGroupBox(tr("Colour picker"), this);
    auto* pickerLayout = new QVBoxLayout(pickerBox);
    pickerLayout->setContentsMargins(0, 6, 0, 0);
    m_colorpickerEditor = new ColorPickerEditor(pickerBox);
    pickerLayout->addWidget(m_colorpickerEditor);
    m_layout->addWidget(pickerBox);

    initOpacitySlider();

    // The rows preview the real toolbar colours, so they must follow the
    // colour tab without waiting for the next time the dialog is opened.
    connect(m_colorEditor,
            &UIcolorEditor::colorsChanged,
            m_buttonList,
            &ButtonListView::refreshIcons);
}

void VisualsEditor::initTranslations()
{
    auto* localLayout = new QHBoxLayout();
    localLayout->addWidget(new QLabel(tr("UI language")));
    m_selectTranslation = new QComboBox(this);

    QStringList translations;
    QString tmpFilename;
    for (const QString& path : PathInfo::translationsPaths()) {
        QDirIterator it(path,
                        QStringList() << QStringLiteral("*.qm"),
                        QDir::NoDotAndDotDot | QDir::Files);
        while (it.hasNext()) {
            it.next();
            tmpFilename = it.fileName();

            if (tmpFilename.startsWith(
                  QStringLiteral("Internationalization_"))) {
                tmpFilename =
                  tmpFilename.remove(QStringLiteral("Internationalization_"))
                    .remove(QStringLiteral(".qm"));
                if (!translations.contains(tmpFilename)) {
                    translations << tmpFilename;
                }
            }
        }
    }
    translations.sort();
    translations.push_front(QStringLiteral("auto"));
    m_selectTranslation->addItems(translations);

    QString language = ConfigHandler().value("uiLanguage").toString();
    m_selectTranslation->setCurrentIndex(
      m_selectTranslation->findText(language));

    connect(m_selectTranslation,
            &QComboBox::currentTextChanged,
            this,
            [this](const QString& text) {
                ConfigHandler().setUiLanguage(text);
                // TODO: Retranslate UI without restart
                QMessageBox::information(
                  this,
                  tr("Configuration"),
                  tr("AIShot must be restarted to apply these changes!"));
            });

    localLayout->addWidget(m_selectTranslation);
    localLayout->addStretch();

    auto* box = new QGroupBox(tr("Language"), this);
    auto* boxLayout = new QVBoxLayout(box);
    boxLayout->addLayout(localLayout);
    m_layout->addWidget(box);
}
