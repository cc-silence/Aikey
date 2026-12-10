#pragma once

// 抠像页：MatAnyone2 出前景 + alpha。实现见 mattebox_page_matte.cpp。

#include "mattebox_page_shared.h"
#include "../controls/task_progress.h"

// 抠像页：MatAnyone 2 时间抠像。参数名见 docs/SPEC，默认值 5060 Ti 推荐。
// 快捷键 Ctrl+R 开始抠像。

class MatteboxBridgeClient;

class MattePage final : public QWidget {
    Q_OBJECT
public:
    explicit MattePage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent = nullptr);

private slots:
    void onPresetChanged(int index);
    void onMatteClicked();
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);
    void onBridgeEvent(const QString &name, const QJsonObject &data);

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void refreshModels();
    void loadPresets();
    void applyPreset(const QJsonObject &preset);
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    QComboBox *m_presetCombo = nullptr;
    QJsonArray m_presets;  // B7：从桥的 getDefaults 读来的预设，别在界面
                           // 里另写一份硬编码，否则两边迟早漂移。
    QComboBox *m_modelCombo = nullptr;
    QSpinBox *m_warmup = nullptr;
    QSpinBox *m_erode = nullptr;
    QSpinBox *m_dilate = nullptr;
    QComboBox *m_maxSizeCombo = nullptr;
    QSpinBox *m_memoryFrames = nullptr;
    QCheckBox *m_longTerm = nullptr;
    QSpinBox *m_anchorEvery = nullptr;
    QCheckBox *m_temporalSmooth = nullptr;
    QDoubleSpinBox *m_smoothStrength = nullptr;
    QSpinBox *m_deflicker = nullptr;
    QComboBox *m_previewCombo = nullptr;
    ActionButton *m_matteButton = nullptr;
    // 停止 + 导出日志在工具栏的 MatteTaskBar 里（mattebox_task_bar.h），
    // 不是这里的取消按钮：以前的 m_cancelButton 是置灰的 Phase 2 占位，
    // CC 2026-12-10 决定加真实停止按钮后由 MatteTaskBar 接替。
    TaskProgress *m_progress = nullptr;
    QLabel *m_statusLabel = nullptr;
    MarkdownView *m_outputView = nullptr;
    int m_pendingRequest = -1;
    QString m_pendingAction;
};

