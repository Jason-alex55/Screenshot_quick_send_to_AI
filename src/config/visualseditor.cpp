// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "visualseditor.h"
#include "config/buttonlistview.h"
#include "config/colorpickereditor.h"
#include "config/extendedslider.h"
#include "config/uicoloreditor.h"
#include "utils/confighandler.h"
#include "utils/uitheme.h"
#include "utils/selectionpill.h"
#include "utils/uicombobox.h"
#include <QButtonGroup>
#include <QToolButton>

#include <QDirIterator>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>

VisualsEditor::VisualsEditor(QWidget* parent)
  : QWidget(parent)
{
    m_layout = new QVBoxLayout();
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(9);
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
    const auto mode = ConfigHandler().uiTheme();
    m_theme->button(mode == "dark" ? 2 : mode == "light" ? 1 : 0)->setChecked(true);
    int opacity = ConfigHandler().contrastOpacity();
    m_opacitySlider->setMapedValue(0, opacity, 255);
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
    initTranslations();

    // Toolbar choices come before colour customisation.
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
    localLayout->addWidget(new QLabel(tr("Theme")));
    auto* segments = new QWidget(this);
    segments->setObjectName("themeSegments");
    auto* choices = new QHBoxLayout(segments);
    choices->setContentsMargins(2, 2, 2, 2);
    choices->setSpacing(0);
    m_theme = new QButtonGroup(segments);
    m_theme->setObjectName("uiTheme");
    const auto selected = ConfigHandler().uiTheme();
    const auto add = [&](int index, const QString& text, const QString& value) {
        auto* button = new QToolButton(segments);
        button->setText(text);
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setProperty("mode", value);
        choices->addWidget(button);
        m_theme->addButton(button, index);
        if (!index || selected == value) {
            button->setChecked(true);
        }
    };
    add(0, tr("Follow system"), "system");
    add(1, tr("Light"), "light");
    add(2, tr("Dark"), "dark");
    auto* indicator = new SelectionPill(segments, SelectionPill::Role::Segment);
    indicator->track(m_theme);
    connect(m_theme, &QButtonGroup::buttonClicked, this, [](QAbstractButton* button) {
        ConfigHandler().setUiTheme(button->property("mode").toString());
        UiTheme::instance().reload();
    });
    localLayout->addWidget(segments);
    localLayout->addSpacing(24);
    localLayout->addWidget(new QLabel(tr("UI language")));
    m_selectTranslation = new UiComboBox(this);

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
    for (const auto& code : translations) {
        const QString display = code == "auto" ? tr("Follow system")
            : (code == "zh_CN" || code == "zh_TW") ? QLocale(code).nativeLanguageName() : code;
        m_selectTranslation->addItem(display, code);
    }

    QString language = ConfigHandler().value("uiLanguage").toString();
    m_selectTranslation->setCurrentIndex(
      m_selectTranslation->findData(language));

    connect(m_selectTranslation,
            &QComboBox::currentIndexChanged,
            this,
            [this] {
                ConfigHandler().setUiLanguage(m_selectTranslation->currentData().toString());
                // TODO: Retranslate UI without restart
                QMessageBox::information(
                  this,
                  tr("Configuration"),
                  tr("AIShot must be restarted to apply these changes!"));
            });

    localLayout->addWidget(m_selectTranslation);
    localLayout->addStretch();

    auto* box = new QGroupBox(tr("Appearance and language"), this);
    auto* boxLayout = new QVBoxLayout(box);
    boxLayout->addLayout(localLayout);

    m_layout->addWidget(box);
}
