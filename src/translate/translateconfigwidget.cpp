// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "translateconfigwidget.h"

#include "componentstore.h"
#include "config/settingsswitch.h"
#include "modelruntime.h"
#include "ocrengine.h"
#include "textanalysis.h"
#include "tools/capturetool.h"
#include "tools/translate/translatetool.h"
#include "translateservice.h"
#include "utils/confighandler.h"

#include "utils/uicombobox.h"
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QVBoxLayout>

using translate::ComponentStore;
using translate::Direction;
using translate::PackageComponent;
using translate::TranslateService;

namespace {

QString defaultModelsRoot()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
      .filePath(QStringLiteral("models"));
}

} // namespace

TranslateConfigWidget::TranslateConfigWidget(QWidget* parent)
  : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    m_introLabel = new QLabel(
      tr("使用本地OCR与本地翻译模型，截图和文字不会上传到网络。"), this);
    m_introLabel->setWordWrap(true);
    m_introLabel->setObjectName(QStringLiteral("translateIntro"));
    layout->addWidget(m_introLabel);

    // ---- translation engine -----------------------------------------------
    auto* engine = new QGroupBox(tr("翻译引擎"), this);
    auto* engineLayout = new QVBoxLayout(engine);
    auto* backendRow = new QHBoxLayout();
    auto* backendCaption = new QLabel(tr("翻译方式"), engine);
    m_backendBox = new UiComboBox(engine);
    m_backendBox->setObjectName(QStringLiteral("translateBackend"));
    m_backendBox->addItem(tr("本地模型（默认，离线可用）"),
                          QStringLiteral("local"));
    m_backendBox->addItem(tr("DeepSeek API（失败时自动回退本地模型）"),
                          QStringLiteral("deepseek"));
    backendRow->addWidget(backendCaption);
    backendRow->addWidget(m_backendBox, 1);
    engineLayout->addLayout(backendRow);
    auto* engineNote = new QLabel(
      tr("OCR 始终在本机完成；选 DeepSeek API 时只有识别出的文字会发到下面的接口，"
         "截图不会上传。未填 Key、网络失败或返回异常时会自动改用本地模型。"),
      engine);
    engineNote->setWordWrap(true);
    engineLayout->addWidget(engineNote);
    layout->addWidget(engine);

    // ---- DeepSeek API settings --------------------------------------------
    m_apiGroup = new QGroupBox(tr("DeepSeek API"), this);
    auto* apiLayout = new QVBoxLayout(m_apiGroup);
    auto* apiGrid = new QGridLayout();
    apiGrid->setHorizontalSpacing(8);
    apiGrid->setVerticalSpacing(8);
    auto* keyCaption = new QLabel(tr("API Key"), m_apiGroup);
    m_apiKeyEdit = new QLineEdit(m_apiGroup);
    m_apiKeyEdit->setObjectName(QStringLiteral("translateDeepSeekKey"));
    m_apiKeyEdit->setEchoMode(QLineEdit::Password);
    m_apiKeyEdit->setPlaceholderText(QStringLiteral("sk-…"));
    m_apiKeyEdit->setToolTip(tr("填写 DeepSeek 开放平台的 API Key。Key 会以明文保存在本机配置文件中，"
                                "请勿在共享电脑上使用。"));
    auto* baseCaption = new QLabel(tr("接口地址"), m_apiGroup);
    m_baseUrlEdit = new QLineEdit(m_apiGroup);
    m_baseUrlEdit->setObjectName(QStringLiteral("translateDeepSeekBaseUrl"));
    m_baseUrlEdit->setPlaceholderText(QStringLiteral("https://api.deepseek.com"));
    auto* modelCaption = new QLabel(tr("模型"), m_apiGroup);
    m_modelEdit = new QLineEdit(m_apiGroup);
    m_modelEdit->setObjectName(QStringLiteral("translateDeepSeekModel"));
    m_modelEdit->setPlaceholderText(QStringLiteral("deepseek-chat"));
    apiGrid->addWidget(keyCaption, 0, 0);
    apiGrid->addWidget(m_apiKeyEdit, 0, 1);
    apiGrid->addWidget(baseCaption, 1, 0);
    apiGrid->addWidget(m_baseUrlEdit, 1, 1);
    apiGrid->addWidget(modelCaption, 2, 0);
    apiGrid->addWidget(m_modelEdit, 2, 1);
    apiLayout->addLayout(apiGrid);
    auto* apiNote = new QLabel(
      tr("只在选择 DeepSeek API 时生效；三项目前留空也可，接口地址和模型留空会使用占位符里的"
         "默认值。修改后自动保存。"),
      m_apiGroup);
    apiNote->setWordWrap(true);
    apiLayout->addWidget(apiNote);
    layout->addWidget(m_apiGroup);

    // ---- downloadable local-translation components ------------------------
    auto* components = new QGroupBox(tr("本地翻译组件"), this);
    auto* componentsLayout = new QVBoxLayout(components);
    auto* componentNote = new QLabel(
      tr("本地翻译按组件下载；基础组件约 22 MB，每个语言方向约 70 MB。"
         "OCR 已随程序提供，无需下载。下载的模型保存在上面的模型目录中，离线可用。"),
      components);
    componentNote->setWordWrap(true);
    componentsLayout->addWidget(componentNote);
    m_componentRowsHost = new QWidget(components);
    m_componentRowsLayout = new QVBoxLayout(m_componentRowsHost);
    m_componentRowsLayout->setContentsMargins(0, 0, 0, 0);
    m_componentRowsLayout->setSpacing(6);
    componentsLayout->addWidget(m_componentRowsHost);
    auto* componentFooter = new QHBoxLayout();
    m_componentSource = new QLabel(components);
    m_componentSource->setWordWrap(true);
    m_componentSource->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_componentRefresh = new QPushButton(tr("刷新列表"), components);
    m_componentRefresh->setObjectName(QStringLiteral("componentRefresh"));
    componentFooter->addWidget(m_componentSource, 1);
    componentFooter->addWidget(m_componentRefresh);
    componentsLayout->addLayout(componentFooter);
    layout->addWidget(components);

    // ---- behaviour ---------------------------------------------------------
    auto* behavior = new QGroupBox(tr("行为"), this);
    auto* behaviorLayout = new QVBoxLayout(behavior);

    m_autoCheck =
      new SettingsSwitch(tr("截图后自动翻译（框选完成后直接在原图位置显示译文）"), behavior);
    m_autoCheck->setToolTip(tr("开启后，每次框选完成约 0.3 秒自动识别并翻译，无需再点「翻译」按钮"));
    behaviorLayout->addWidget(m_autoCheck);

    m_showButtonCheck =
      new SettingsSwitch(tr("在截图工具栏显示「翻译」按钮"), behavior);
    behaviorLayout->addWidget(m_showButtonCheck);

    auto* directionRow = new QHBoxLayout();
    auto* directionCaption = new QLabel(tr("默认语言方向"), behavior);
    m_directionBox = new UiComboBox(behavior);
    m_directionBox->addItem(tr("自动判断（中文→英文 / 英文→中文 / 日文→中文）"),
                            QStringLiteral("auto"));
    m_directionBox->addItem(tr("中文 → 英文"), QStringLiteral("zh-en"));
    m_directionBox->addItem(tr("英文 → 中文"), QStringLiteral("en-zh"));
    m_directionBox->addItem(tr("中文 → 日文"), QStringLiteral("zh-ja"));
    m_directionBox->addItem(tr("日文 → 中文"), QStringLiteral("ja-zh"));
    directionRow->addWidget(directionCaption);
    directionRow->addWidget(m_directionBox, 1);
    behaviorLayout->addLayout(directionRow);
    layout->addWidget(behavior);

    // ---- preload -----------------------------------------------------------
    auto* preload = new QGroupBox(tr("提前加载进内存"), this);
    auto* preloadLayout = new QVBoxLayout(preload);
    m_preloadOcrCheck =
      new SettingsSwitch(tr("启动时预加载 OCR 模型（约 50 MB）"), preload);
    m_preloadMtCheck =
      new SettingsSwitch(tr("启动时预加载翻译模型（约 250 MB）"), preload);
    preloadLayout->addWidget(m_preloadOcrCheck);
    preloadLayout->addWidget(m_preloadMtCheck);
    auto* preloadNote = new QLabel(
      tr("预加载在后台线程进行，不挡启动。模型不常驻时，第一次点击翻译会先加载模型"
         "（中→日 / 日→中模型约 1–2 秒，其余约 0.5 秒）。预加载翻译模型会加载"
         "上面所选的方向，「自动」时预加载中文→英文。"),
      preload);
    preloadNote->setWordWrap(true);
    preloadLayout->addWidget(preloadNote);
    auto* warmRow = new QHBoxLayout();
    m_warmButton = new QPushButton(tr("现在加载所选模型"), preload);
    m_warmStatus = new QLabel(preload);
    m_warmStatus->setWordWrap(true);
    warmRow->addWidget(m_warmButton);
    warmRow->addWidget(m_warmStatus, 1);
    preloadLayout->addLayout(warmRow);
    layout->addWidget(preload);

    // ---- models ------------------------------------------------------------
    auto* models = new QGroupBox(tr("模型文件"), this);
    auto* modelsLayout = new QVBoxLayout(models);
    auto* dirRow = new QHBoxLayout();
    auto* dirCaption = new QLabel(tr("模型目录"), models);
    m_dirEdit = new QLineEdit(models);
    m_dirEdit->setPlaceholderText(defaultModelsRoot());
    m_dirEdit->setToolTip(tr("留空使用默认目录。目录下需要 ocr/（det.onnx、rec.onnx）和 "
                             "translation/zh-en|en-zh|zh-ja|ja-zh/（model.bin、config.json、"
                             "source.spm、target.spm）。也可以设置环境变量 AISHOT_MODELS_DIR。"));
    auto* browse = new QPushButton(tr("浏览…"), models);
    dirRow->addWidget(dirCaption);
    dirRow->addWidget(m_dirEdit, 1);
    dirRow->addWidget(browse);
    modelsLayout->addLayout(dirRow);

    m_modelsStatus = new QLabel(models);
    m_modelsStatus->setWordWrap(true);
    m_modelsStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    modelsLayout->addWidget(m_modelsStatus);
    layout->addWidget(models);
    layout->addStretch(1);

    // ---- wiring ------------------------------------------------------------
    connect(m_backendBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) {
                ConfigHandler().setTranslateBackend(
                  m_backendBox->currentData().toString());
                refreshBackendState();
            });
    auto saveApiFields = [this]() { saveDeepSeekFields(); };
    connect(m_apiKeyEdit, &QLineEdit::editingFinished, this, saveApiFields);
    connect(m_baseUrlEdit, &QLineEdit::editingFinished, this, saveApiFields);
    connect(m_modelEdit, &QLineEdit::editingFinished, this, saveApiFields);
    connect(m_autoCheck, &QCheckBox::toggled, this, [](bool checked) {
        ConfigHandler().setTranslateAutoAfterCapture(checked);
    });
    connect(m_showButtonCheck, &QCheckBox::toggled, this, [](bool checked) {
        // Keep the settings switch and the customise-page button list in
        // sync: "show translate button" is the same checkbox the user sees
        // under 自定义界面 → 工具栏按钮.
        ConfigHandler config;
        QList<CaptureTool::Type> buttons = config.buttons();
        if (checked) {
            QVector<CaptureTool::Type> entries = buttons.toVector();
            translate::ensureTranslationToolbarEntry(&entries);
            buttons = entries.toList();
        } else {
            buttons.removeAll(CaptureTool::TYPE_TRANSLATE);
        }
        config.setTranslateShowButton(checked);
        config.setButtons(buttons);
    });
    connect(m_directionBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        ConfigHandler().setTranslateTargetDirection(m_directionBox->currentData().toString());
    });
    connect(m_preloadOcrCheck, &QCheckBox::toggled, this, [](bool checked) {
        ConfigHandler().setTranslatePreloadOcr(checked);
    });
    connect(m_preloadMtCheck, &QCheckBox::toggled, this, [](bool checked) {
        ConfigHandler().setTranslatePreloadModels(checked);
    });
    connect(m_warmButton, &QPushButton::clicked, this, &TranslateConfigWidget::warmUpNow);
    connect(browse, &QPushButton::clicked, this, &TranslateConfigWidget::browseForFolder);
    connect(m_dirEdit, &QLineEdit::editingFinished, this, &TranslateConfigWidget::saveModelsDir);
    connect(m_dirEdit, &QLineEdit::textChanged, this, [this](const QString&) {
        refreshModelStatus();
    });

    auto* service = TranslateService::instance();
    connect(service, &TranslateService::ocrReady, this, [this](bool ok, const QString& error, qint64 ms) {
        m_warmStatus->setText(ok ? tr("OCR 模型已就绪（%1 ms）").arg(ms)
                                 : tr("OCR 模型加载失败：%1").arg(error));
        refreshModelStatus();
    });
    connect(service, &TranslateService::mtReady, this, [this](const QString&, bool ok, const QString& error, qint64 ms) {
        m_warmStatus->setText(ok ? tr("翻译模型已就绪（%1 ms）").arg(ms)
                                 : tr("翻译模型加载失败：%1").arg(error));
        refreshModelStatus();
    });

    auto* store = ComponentStore::instance();
    connect(store, &ComponentStore::manifestChanged, this, [this]() {
        refreshComponentPanel();
        refreshModelStatus();
    });
    connect(store, &ComponentStore::componentChanged, this, [this](const QString& id) {
        updateComponentRow(id);
        updateComponentSummary();
    });
    connect(store, &ComponentStore::componentFinished, this, [this](const QString&, bool, const QString&) {
        refreshModelStatus();
    });
    connect(m_componentRefresh, &QPushButton::clicked, store, [store]() {
        store->reloadManifest();
    });

    updateComponents();
}

QString TranslateConfigWidget::effectiveModelsRoot() const
{
    const QByteArray env = qgetenv("AISHOT_MODELS_DIR");
    if (!env.isEmpty()) {
        return QString::fromLocal8Bit(env);
    }
    const QString typed = m_dirEdit != nullptr ? m_dirEdit->text().trimmed() : QString();
    return typed.isEmpty() ? defaultModelsRoot() : typed;
}

void TranslateConfigWidget::updateComponents()
{
    ConfigHandler config;
    const QSignalBlocker blockBackend(m_backendBox);
    const QSignalBlocker blockKey(m_apiKeyEdit);
    const QSignalBlocker blockBase(m_baseUrlEdit);
    const QSignalBlocker blockModel(m_modelEdit);
    const QSignalBlocker blockAuto(m_autoCheck);
    const QSignalBlocker blockButton(m_showButtonCheck);
    const QSignalBlocker blockDirection(m_directionBox);
    const QSignalBlocker blockPreOcr(m_preloadOcrCheck);
    const QSignalBlocker blockPreMt(m_preloadMtCheck);
    const QSignalBlocker blockDir(m_dirEdit);
    m_autoCheck->setChecked(config.translateAutoAfterCapture());
    m_showButtonCheck->setChecked(config.translateShowButton() &&
                                  config.buttons().contains(CaptureTool::TYPE_TRANSLATE));
    const QString direction = config.translateTargetDirection();
    const int index = m_directionBox->findData(direction.isEmpty() ? QStringLiteral("auto") : direction);
    m_directionBox->setCurrentIndex(index >= 0 ? index : 0);
    m_preloadOcrCheck->setChecked(config.translatePreloadOcr());
    m_preloadMtCheck->setChecked(config.translatePreloadModels());
    m_dirEdit->setText(config.translateModelsDir());
    {
        const QString backend = config.translateBackend().trimmed().toLower();
        m_backendBox->setCurrentIndex(
          m_backendBox->findData(backend == QStringLiteral("deepseek")
                                   ? QStringLiteral("deepseek")
                                   : QStringLiteral("local")));
        m_apiKeyEdit->setText(config.translateDeepSeekApiKey());
        m_baseUrlEdit->setText(config.translateDeepSeekBaseUrl());
        m_modelEdit->setText(config.translateDeepSeekModel());
        refreshBackendState();
    }
    refreshModelStatus();
    if (m_warmStatus != nullptr && m_warmStatus->text().isEmpty()) {
        const bool ocrLoaded = TranslateService::instance()->isOcrLoaded();
        m_warmStatus->setText(ocrLoaded ? tr("OCR 模型已在内存中") : QString());
    }
    refreshComponentPanel();
}

void TranslateConfigWidget::refreshBackendState()
{
    const bool remote =
      m_backendBox != nullptr &&
      m_backendBox->currentData().toString() == QStringLiteral("deepseek");
    if (m_introLabel != nullptr) {
        m_introLabel->setText(
          remote
            ? tr("使用本地OCR与 DeepSeek API 翻译，截图不会上传，但识别出的文字会发送到 DeepSeek 服务器。")
            : tr("使用本地OCR与本地翻译模型，截图和文字不会上传到网络。"));
    }
    if (m_apiGroup != nullptr) {
        m_apiGroup->setEnabled(remote);
    }
}

void TranslateConfigWidget::saveDeepSeekFields()
{
    ConfigHandler config;
    config.setTranslateDeepSeekApiKey(m_apiKeyEdit->text().trimmed());
    config.setTranslateDeepSeekBaseUrl(m_baseUrlEdit->text().trimmed());
    config.setTranslateDeepSeekModel(m_modelEdit->text().trimmed());
}

void TranslateConfigWidget::refreshModelStatus()
{
    if (m_modelsStatus == nullptr) {
        return;
    }
    const QString root = effectiveModelsRoot();
    const QString ocrDir = translate::resolveOcrModelDir(root);
    const bool ocrOk = QFileInfo::exists(QDir(ocrDir).filePath(QStringLiteral("det.onnx"))) &&
                       QFileInfo::exists(QDir(ocrDir).filePath(QStringLiteral("rec.onnx")));
    QStringList missing;
    QStringList ok;
    if (ocrOk) {
        ok << QStringLiteral("OCR");
    } else {
        missing << QStringLiteral("OCR（ocr/det.onnx、ocr/rec.onnx）");
    }
    if (translate::localRuntimeInstalled(root)) {
        ok << tr("翻译运行时");
    } else {
        missing << tr("本地翻译基础组件（runtime/ctranslate2.dll、libiomp5md.dll）");
    }
    const QVector<Direction> directions = translate::allDirections();
    for (Direction direction : directions) {
        const QString id = translate::directionId(direction);
        const QDir dir(QDir(root).filePath(QStringLiteral("translation/") + id));
        const bool present = QFileInfo::exists(dir.filePath(QStringLiteral("model.bin"))) &&
                             QFileInfo::exists(dir.filePath(QStringLiteral("config.json"))) &&
                             QFileInfo::exists(dir.filePath(QStringLiteral("source.spm"))) &&
                             QFileInfo::exists(dir.filePath(QStringLiteral("target.spm")));
        if (present) {
            ok << id;
        } else {
            missing << id;
        }
    }
    QString text = tr("当前模型目录：%1").arg(QDir::toNativeSeparators(root));
    if (!missing.isEmpty()) {
        text += QLatin1Char('\n') + tr("缺少：%1。缺少的模型点击对应功能时会给出明确提示，"
                                       "其他功能不受影响。").arg(missing.join(QStringLiteral("、")));
    }
    if (!ok.isEmpty()) {
        text += QLatin1Char('\n') + tr("已安装：%1").arg(ok.join(QStringLiteral("、")));
    }
    if (qEnvironmentVariableIsSet("AISHOT_MODELS_DIR")) {
        text += QLatin1Char('\n') + tr("注意：环境变量 AISHOT_MODELS_DIR 已设置，临时覆盖了这里的目录。");
    }
    m_modelsStatus->setText(text);
}

void TranslateConfigWidget::saveModelsDir()
{
    const QString typed = m_dirEdit->text().trimmed();
    ConfigHandler().setTranslateModelsDir(typed);
    refreshModelStatus();
}

void TranslateConfigWidget::browseForFolder()
{
    const QString start = m_dirEdit->text().trimmed().isEmpty() ? defaultModelsRoot()
                                                                : m_dirEdit->text().trimmed();
    const QString picked = QFileDialog::getExistingDirectory(
      this, tr("选择模型目录"), start);
    if (!picked.isEmpty()) {
        m_dirEdit->setText(QDir::toNativeSeparators(picked));
        saveModelsDir();
    }
}

void TranslateConfigWidget::warmUpNow()
{
    auto* service = TranslateService::instance();
    if (m_preloadOcrCheck->isChecked() || !service->isOcrLoaded()) {
        m_warmStatus->setText(tr("正在加载 OCR 模型…"));
        service->preloadOcr();
    }
    QString direction = m_directionBox->currentData().toString();
    if (direction.isEmpty() || direction == QStringLiteral("auto")) {
        direction = QStringLiteral("zh-en");
    }
    if (m_preloadMtCheck->isChecked() || !service->isMtLoaded(direction)) {
        m_warmStatus->setText(tr("正在加载翻译模型（%1）…").arg(direction));
        service->preloadTranslation(direction);
    }
}

void TranslateConfigWidget::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    // Ask for the component list the first time the page is shown (it is no
    // use before that and avoids touching the network during startup).
    if (!m_manifestRequested) {
        m_manifestRequested = true;
        auto* store = ComponentStore::instance();
        if (!store->manifestLoaded() && !store->manifestLoading()) {
            store->reloadManifest();
        }
    }
}

void TranslateConfigWidget::refreshComponentPanel()
{
    if (m_componentRowsLayout == nullptr) {
        return;
    }
    for (const ComponentRow& row : m_componentRows) {
        if (row.widget != nullptr) {
            row.widget->deleteLater();
        }
    }
    m_componentRows.clear();
    auto* store = ComponentStore::instance();
    const QVector<PackageComponent> list = store->components();
    for (const PackageComponent& comp : list) {
        auto* rowWidget = new QWidget(m_componentRowsHost);
        rowWidget->setObjectName(QStringLiteral("componentRow_") + comp.id);
        auto* rowLayout = new QHBoxLayout(rowWidget);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(8);
        auto* textColumn = new QVBoxLayout();
        textColumn->setSpacing(1);
        auto* title = new QLabel(comp.name, rowWidget);
        QFont titleFont = title->font();
        titleFont.setBold(true);
        title->setFont(titleFont);
        auto* detail = new QLabel(rowWidget);
        detail->setWordWrap(true);
        detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
        textColumn->addWidget(title);
        textColumn->addWidget(detail);
        auto* progress = new QProgressBar(rowWidget);
        progress->setRange(0, 1000);
        progress->setTextVisible(false);
        progress->setFixedWidth(96);
        progress->hide();
        auto* action = new QPushButton(rowWidget);
        action->setObjectName(QStringLiteral("componentAction_") + comp.id);
        action->setMinimumWidth(72);
        connect(action, &QPushButton::clicked, this, [this, id = comp.id]() {
            onComponentAction(id);
        });
        rowLayout->addLayout(textColumn, 1);
        rowLayout->addWidget(progress);
        rowLayout->addWidget(action);
        m_componentRowsLayout->addWidget(rowWidget);
        ComponentRow row;
        row.widget = rowWidget;
        row.detail = detail;
        row.progress = progress;
        row.action = action;
        m_componentRows.insert(comp.id, row);
    }
    for (auto it = m_componentRows.constBegin(); it != m_componentRows.constEnd(); ++it) {
        updateComponentRow(it.key());
    }
    updateComponentSummary();
}

void TranslateConfigWidget::updateComponentRow(const QString& id)
{
    auto it = m_componentRows.find(id);
    if (it == m_componentRows.end() || it->widget == nullptr) {
        return;
    }
    auto* store = ComponentStore::instance();
    const PackageComponent comp = store->component(id);
    if (comp.id.isEmpty()) {
        return;
    }
    ComponentRow& row = *it;
    const qint64 totalBytes = qMax<qint64>(1, comp.totalBytes());
    const qint64 received = store->received(id);
    const auto mb = [](qint64 bytes) {
        return QString::number(double(bytes) / (1024.0 * 1024.0), 'f', 1);
    };
    const QString sizeText = tr("%1 MB").arg(mb(comp.totalBytes()));
    QString detail;
    switch (store->state(id)) {
    case ComponentStore::State::Installed:
        detail = tr("已安装 · %1").arg(sizeText);
        if (!comp.description.isEmpty()) {
            detail = comp.description + QStringLiteral(" · ") + detail;
        }
        row.action->setText(tr("删除"));
        row.action->setEnabled(true);
        row.progress->hide();
        break;
    case ComponentStore::State::Queued:
        detail = tr("排队等待下载 · %1").arg(sizeText);
        row.action->setText(tr("取消"));
        row.action->setEnabled(true);
        row.progress->setValue(0);
        row.progress->show();
        break;
    case ComponentStore::State::Downloading: {
        const int permille = int(qBound<qint64>(qint64(0), received * 1000 / totalBytes, qint64(1000)));
        detail = tr("正在下载 %1 MB / %2 MB（%3%）")
                   .arg(mb(received), mb(totalBytes))
                   .arg(permille / 10);
        row.action->setText(tr("取消"));
        row.action->setEnabled(true);
        row.progress->setValue(permille);
        row.progress->show();
        break;
    }
    case ComponentStore::State::Verifying:
        detail = tr("正在校验 / 解压文件…");
        row.action->setText(tr("取消"));
        row.action->setEnabled(false);
        row.progress->setValue(1000);
        row.progress->show();
        break;
    case ComponentStore::State::Error:
        detail = tr("下载失败：%1").arg(store->error(id));
        if (!comp.description.isEmpty()) {
            detail = comp.description + QStringLiteral(" · ") + detail;
        }
        row.action->setText(tr("重试"));
        row.action->setEnabled(true);
        row.progress->hide();
        break;
    case ComponentStore::State::Missing:
    default:
        detail = comp.description.isEmpty()
                   ? tr("未安装 · %1").arg(sizeText)
                   : tr("%1 · 未安装 · %2").arg(comp.description, sizeText);
        row.action->setText(tr("下载"));
        row.action->setEnabled(true);
        row.progress->hide();
        break;
    }
    row.detail->setText(detail);
}

void TranslateConfigWidget::updateComponentSummary()
{
    if (m_componentSource == nullptr) {
        return;
    }
    auto* store = ComponentStore::instance();
    const QString base = store->baseUrl();
    QString text = base.isEmpty()
                     ? tr("下载源：未配置")
                     : tr("下载源：%1").arg(base);
    if (store->manifestLoading()) {
        text += QStringLiteral("  ") + tr("（正在获取组件列表…）");
    } else if (!store->manifestError().isEmpty()) {
        text += QStringLiteral("  ") + tr("（%1）").arg(store->manifestError());
    } else if (store->manifestLoaded()) {
        int installed = 0;
        const QVector<PackageComponent> list = store->components();
        for (const PackageComponent& comp : list) {
            if (store->isInstalled(comp.id)) {
                ++installed;
            }
        }
        text += QStringLiteral("  ") +
                tr("（已安装 %1 / %2 个组件）").arg(installed).arg(list.size());
    }
    m_componentSource->setText(text);
}

void TranslateConfigWidget::onComponentAction(const QString& id)
{
    auto* store = ComponentStore::instance();
    const PackageComponent comp = store->component(id);
    if (comp.id.isEmpty()) {
        return;
    }
    switch (store->state(id)) {
    case ComponentStore::State::Missing:
    case ComponentStore::State::Error:
        store->download(id);
        break;
    case ComponentStore::State::Queued:
    case ComponentStore::State::Downloading:
        store->cancel(id);
        break;
    case ComponentStore::State::Installed: {
        const auto answer = QMessageBox::question(
          this,
          tr("删除本地翻译组件"),
          tr("确定删除「%1」吗？删除后需要重新下载才能离线使用。").arg(comp.name));
        if (answer == QMessageBox::Yes) {
            store->remove(id);
            refreshModelStatus();
        }
        break;
    }
    case ComponentStore::State::Verifying:
        break;
    }
}
