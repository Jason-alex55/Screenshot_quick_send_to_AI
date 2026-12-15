// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QWidget>

class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;

// Settings tab for local OCR and in-place translation: behaviour switches,
// preloading, default language direction and the model folder (with a status
// readout of which model files are actually installed).
class TranslateConfigWidget : public QWidget
{
    Q_OBJECT
public:
    explicit TranslateConfigWidget(QWidget* parent = nullptr);

public slots:
    void updateComponents();

private:
    QString effectiveModelsRoot() const;
    void refreshModelStatus();
    void browseForFolder();
    void warmUpNow();
    void saveModelsDir();
    void refreshBackendState();
    void saveDeepSeekFields();

    QLabel* m_introLabel{ nullptr };
    QComboBox* m_backendBox{ nullptr };
    QGroupBox* m_apiGroup{ nullptr };
    QLineEdit* m_apiKeyEdit{ nullptr };
    QLineEdit* m_baseUrlEdit{ nullptr };
    QLineEdit* m_modelEdit{ nullptr };
    QCheckBox* m_autoCheck{ nullptr };
    QCheckBox* m_showButtonCheck{ nullptr };
    QComboBox* m_directionBox{ nullptr };
    QCheckBox* m_preloadOcrCheck{ nullptr };
    QCheckBox* m_preloadMtCheck{ nullptr };
    QPushButton* m_warmButton{ nullptr };
    QLabel* m_warmStatus{ nullptr };
    QLineEdit* m_dirEdit{ nullptr };
    QLabel* m_modelsStatus{ nullptr };
};
