// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "aiconfigwidget.h"
#include "quickcommandeditor.h"
#include "prompteditor.h"
#include <QPlainTextEdit>
#include "settingsswitch.h"

#include "ai/aiproviders.h"
#include "core/flameshot.h"
#include "utils/confighandler.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QCoreApplication>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {

void clearLayout(QLayout* layout)
{
    if (layout == nullptr) {
        return;
    }
    while (QLayoutItem* item = layout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
}

} // namespace

AiConfigWidget::AiConfigWidget(QWidget* parent)
  : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto* intro = new QLabel(
      tr("Choose the default AI service; it is the leftmost tab and send "
         "target in the AI window."),
      this);
    intro->setWordWrap(true);
    intro->setContentsMargins(14, 0, 14, 0);
    layout->addWidget(intro);

    auto* group = new QGroupBox(tr("Default service"), this);
    auto* groupLayout = new QVBoxLayout(group);

    m_providerListLayout = new QVBoxLayout();
    m_providerListLayout->setSpacing(7);
    groupLayout->addLayout(m_providerListLayout);

    auto* buttonRow = new QHBoxLayout();
    m_signInButton = new QPushButton(group);
    buttonRow->addWidget(m_signInButton);
    buttonRow->addStretch(1);
    groupLayout->addLayout(buttonRow);

    m_statusLabel = new QLabel(group);
    m_statusLabel->setWordWrap(true);
    groupLayout->addWidget(m_statusLabel);

    layout->addWidget(group);

    // Custom AI websites. A custom tab is a normal embedded page in its own
    // isolated profile; the injection layer tries several fallbacks because
    // third-party chat pages do not share DeepSeek/Doubao's markup.
    auto* customGroup = new QGroupBox(tr("Custom AI websites"), this);
    auto* customLayout = new QVBoxLayout(customGroup);

    auto* customHint = new QLabel(
      tr("Add any AI chat website. It gets its own tab in the AI window and "
         "profile; screenshots are injected by trying several methods "
         "(file input, upload button, paste/drop, clipboard)."),
      customGroup);
    customHint->setWordWrap(true);
    customLayout->addWidget(customHint);

    auto* addRow = new QHBoxLayout();
    m_customNameEdit = new QLineEdit(customGroup);
    m_customNameEdit->setPlaceholderText(tr("Name (optional)"));
    m_customNameEdit->setMaxLength(48);
    addRow->addWidget(m_customNameEdit, 1);

    m_customUrlEdit = new QLineEdit(customGroup);
    m_customUrlEdit->setPlaceholderText(tr("https://example.com/chat"));
    m_customUrlEdit->setClearButtonEnabled(true);
    addRow->addWidget(m_customUrlEdit, 2);

    m_addCustomButton = new QPushButton(tr("Add"), customGroup);
    addRow->addWidget(m_addCustomButton);
    customLayout->addLayout(addRow);

    m_customErrorLabel = new QLabel(customGroup);
    m_customErrorLabel->setWordWrap(true);
    m_customErrorLabel->setStyleSheet(QStringLiteral("color: #c0392b;"));
    m_customErrorLabel->hide();
    customLayout->addWidget(m_customErrorLabel);

    m_customListLayout = new QVBoxLayout();
    m_customListLayout->setSpacing(4);
    customLayout->addLayout(m_customListLayout);

    // Keep the service controls together below the frequent sending options.

    // Sending behaviour. Off = the historical flow: the screenshot is attached
    // and stays in the composer until the user presses the page's Send button.
    auto* sendGroup = new QGroupBox(tr("Sending"), this);
    auto* sendLayout = new QVBoxLayout(sendGroup);

    m_promptEdit = new PromptEditor(tr("Default prompt"),
      tr("What should AI do with the screenshot? Leave blank to send the image alone."),
      500, sendGroup);
    m_promptEdit->edit()->setObjectName("aiDefaultPrompt");
    sendLayout->setSpacing(10);
    sendLayout->addWidget(m_promptEdit);

    m_autoSendCheck =
      new SettingsSwitch(tr("Send the screenshot automatically"), sendGroup);
    sendLayout->addWidget(m_autoSendCheck);
    m_quickInput = new SettingsSwitch(
      tr("Show a question box after selecting a region"), sendGroup);
    m_quickInput->setObjectName("aiQuickInput");
    connect(m_quickInput, &QCheckBox::toggled, this, [](bool enabled) {
        ConfigHandler().setAiQuickInput(enabled);
    });
    sendLayout->addWidget(m_quickInput);
    layout->addWidget(sendGroup);
    layout->addWidget(new QuickCommandEditor(this));
    layout->addWidget(customGroup);

    auto* guideButton =
      new QPushButton(tr("Run the getting-started guide"), this);
    guideButton->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    auto* guideRow = new QHBoxLayout();
    guideRow->addWidget(guideButton);
    guideRow->addStretch();
    layout->addLayout(guideRow);
    layout->addStretch(1);

    connect(m_signInButton, &QPushButton::clicked, this, [this]() {
        Flameshot::instance()->useWebProvider(selectedProviderId());
    });
    connect(guideButton, &QPushButton::clicked, this, []() {
        Flameshot::instance()->showWelcomeWizard();
    });
    connect(m_autoSendCheck, &QCheckBox::toggled, this, [this](bool checked) {
        ConfigHandler().setAutoSendAiScreenshot(checked);
        updateComponents();
    });
    connect(m_promptEdit, &PromptEditor::textEdited, this,
            [](const QString& text) {
                ConfigHandler().setAiScreenshotPrompt(text.trimmed());
            });
    connect(m_addCustomButton, &QPushButton::clicked, this,
            &AiConfigWidget::addCustomProvider);
    connect(m_customUrlEdit, &QLineEdit::returnPressed, this,
            &AiConfigWidget::addCustomProvider);

    updateComponents();
}

QString AiConfigWidget::selectedProviderId() const
{
    for (auto it = m_providerRadios.constBegin();
         it != m_providerRadios.constEnd();
         ++it) {
        if (it.value() != nullptr && it.value()->isChecked()) {
            return it.key();
        }
    }
    const QString configured = ConfigHandler().defaultAiProvider();
    if (m_providerRadios.contains(configured)) {
        return configured;
    }
    if (m_providerRadios.contains(QStringLiteral("chatgpt"))) {
        return QStringLiteral("chatgpt");
    }
    return m_providerRadios.isEmpty() ? QString() : m_providerRadios.constBegin().key();
}

void AiConfigWidget::applyProviderChoice(const QString& providerId)
{
    if (providerId.isEmpty()) {
        return;
    }
    ConfigHandler().setDefaultAiProvider(providerId);
    if (Flameshot::instance() != nullptr) {
        Flameshot::instance()->setDefaultAiProvider(providerId);
    }
    refreshSelectionUi();
}

void AiConfigWidget::rebuildProviderList()
{
    if (m_providerListLayout == nullptr) {
        return;
    }
    clearLayout(m_providerListLayout);
    m_providerRadios.clear();
    m_providerNames.clear();
    if (m_providerGroup != nullptr) {
        delete m_providerGroup;
    }
    m_providerGroup = new QButtonGroup(this);
    m_providerGroup->setExclusive(true);

    const QVector<AiProviderSpec> providers = ai::allProviders();
    const QString configured = ConfigHandler().defaultAiProvider();
    QString toCheck = configured;
    if (toCheck.isEmpty() || !std::any_of(providers.cbegin(),
                                          providers.cend(),
                                          [&toCheck](const AiProviderSpec& spec) {
                                              return spec.id == toCheck;
                                          })) {
        toCheck = QStringLiteral("chatgpt");
    }
    bool checkedAny = false;
    for (const AiProviderSpec& spec : providers) {
        const QString label = spec.id == QStringLiteral("doubao")
                                ? tr("Doubao (豆包)")
                                : spec.name;
        auto* radio = new QRadioButton(label, this);
        radio->setToolTip(spec.url);
        radio->setProperty("providerId", spec.id);
        m_providerGroup->addButton(radio);
        m_providerListLayout->addWidget(radio);
        if (spec.id == toCheck && !checkedAny) {
            radio->setChecked(true);
            checkedAny = true;
        }
        m_providerRadios.insert(spec.id, radio);
        m_providerNames.insert(spec.id, label);
    }
    if (!checkedAny && !m_providerRadios.isEmpty()) {
        m_providerRadios.constBegin().value()->setChecked(true);
    }
    for (auto it = m_providerRadios.constBegin();
         it != m_providerRadios.constEnd();
         ++it) {
        const QString id = it.key();
        connect(it.value(), &QRadioButton::toggled, this, [this, id](bool checked) {
            if (checked) {
                applyProviderChoice(id);
            }
        });
    }
    refreshSelectionUi();
}

void AiConfigWidget::rebuildCustomList()
{
    if (m_customListLayout == nullptr) {
        return;
    }
    clearLayout(m_customListLayout);
    const QVector<AiProviderSpec> customs = ai::customProvidersFromConfig();
    if (customs.isEmpty()) {
        auto* empty = new QLabel(tr("No custom websites yet."), this);
        empty->setStyleSheet(QStringLiteral("color: palette(mid);"));
        m_customListLayout->addWidget(empty);
        return;
    }
    for (const AiProviderSpec& spec : customs) {
        auto* row = new QWidget(this);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(8);

        auto* text = new QLabel(
          QStringLiteral("<b>%1</b> — %2").arg(spec.name.toHtmlEscaped(),
                                               spec.url.toHtmlEscaped()),
          row);
        text->setToolTip(spec.url);
        text->setTextFormat(Qt::RichText);
        text->setWordWrap(true);
        rowLayout->addWidget(text, 1);

        auto* remove = new QPushButton(tr("Remove"), row);
        remove->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        const QString id = spec.id;
        connect(remove, &QPushButton::clicked, this, [this, id]() {
            removeCustomProvider(id);
        });
        rowLayout->addWidget(remove);
        m_customListLayout->addWidget(row);
    }
}

void AiConfigWidget::refreshSelectionUi()
{
    const QString id = selectedProviderId();
    const QString name = m_providerNames.value(id, id);
    const bool haveProvider = !id.isEmpty();
    m_signInButton->setEnabled(haveProvider);
    if (!haveProvider) {
        m_signInButton->setText(tr("Open and sign in"));
        m_statusLabel->setText(tr("No AI service is selected."));
        return;
    }
    m_signInButton->setText(tr("Open %1 and sign in").arg(name));
    m_statusLabel->setText(
      tr("Screenshots currently go to %1. Open the page once to sign in; "
         "later captures reuse the same session.")
        .arg(name));
}

void AiConfigWidget::addCustomProvider()
{
    m_customErrorLabel->clear();
    m_customErrorLabel->hide();
    QString error;
    const QString url = ai::normalizeWebsiteUrl(m_customUrlEdit->text(), &error);
    if (url.isEmpty()) {
        m_customErrorLabel->setText(error);
        m_customErrorLabel->show();
        return;
    }
    QVector<AiProviderSpec> customs = ai::customProvidersFromConfig();
    for (const AiProviderSpec& existing : customs) {
        if (existing.url.compare(url, Qt::CaseInsensitive) == 0) {
            m_customErrorLabel->setText(
              tr("This website is already in the list (%1).").arg(existing.name));
            m_customErrorLabel->show();
            return;
        }
    }
    QString name = m_customNameEdit->text().trimmed();
    if (name.isEmpty()) {
        name = ai::defaultProviderName(url);
    }
    if (name.size() > 48) {
        name = name.left(48);
    }
    QStringList existingIds;
    for (const AiProviderSpec& spec : ai::allProviders()) {
        existingIds.append(spec.id);
    }
    const QString id = ai::newCustomProviderId(existingIds);
    customs.append({ id, name, url, false });
    ai::saveCustomProviders(customs);
    // A site the user just added becomes the default target, so the next
    // screenshot (and the AI window tab list) uses it immediately.
    ConfigHandler().setDefaultAiProvider(id);
    if (Flameshot::instance() != nullptr) {
        Flameshot::instance()->reloadAiProviders();
        Flameshot::instance()->setDefaultAiProvider(id);
    }
    m_customNameEdit->clear();
    m_customUrlEdit->clear();
    updateComponents();
}

void AiConfigWidget::removeCustomProvider(const QString& providerId)
{
    QVector<AiProviderSpec> customs = ai::customProvidersFromConfig();
    QString removedName;
    for (int i = 0; i < customs.size(); ++i) {
        if (customs.at(i).id == providerId) {
            removedName = customs.at(i).name;
            customs.removeAt(i);
            break;
        }
    }
    if (removedName.isEmpty()) {
        return;
    }
    const auto answer = QMessageBox::question(
      this,
      tr("Remove custom AI"),
      tr("Remove %1 from the AI services? Its login session and page tab "
         "will be deleted.")
        .arg(removedName),
      QMessageBox::Yes | QMessageBox::No,
      QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        return;
    }
    ai::saveCustomProviders(customs);
    if (ConfigHandler().defaultAiProvider() == providerId) {
        ConfigHandler().setDefaultAiProvider(QStringLiteral("chatgpt"));
    }
    if (ConfigHandler().quickAskAiProvider() == providerId) {
        ConfigHandler().setQuickAskAiProvider(QString());
    }
    if (Flameshot::instance() != nullptr) {
        Flameshot::instance()->reloadAiProviders();
    }
    updateComponents();
}

void AiConfigWidget::updateComponents()
{
    rebuildProviderList();
    rebuildCustomList();

    const bool autoSend = ConfigHandler().autoSendAiScreenshot();
    const QSignalBlocker blockAutoSend(m_autoSendCheck);
    m_autoSendCheck->setChecked(autoSend);
    const QSignalBlocker blockInput(m_quickInput);
    m_quickInput->setChecked(ConfigHandler().aiQuickInput());
    m_promptEdit->setPrompt(ConfigHandler().aiScreenshotPrompt());
    m_customErrorLabel->clear();
    m_customErrorLabel->hide();
}
