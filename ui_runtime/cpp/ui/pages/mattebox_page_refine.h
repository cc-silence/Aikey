#pragma once

// 精修页：ViTMatte 修 alpha，去溢色、撤销。实现见 mattebox_page_refine.cpp。

#include "mattebox_page_shared.h"
#include "../controls/task_progress.h"

// 精修页：ViTMatte，只对关键帧用。对比前后、撤销、重置都有。

class MatteboxBridgeClient;
class QShowEvent;

class RefinePage final : public QWidget {
    Q_OBJECT
public:
    explicit RefinePage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                        QWidget *parent = nullptr);

protected:
    // R13-1：同 SelectPage，每次切回按当前工程刷新关键帧上限和提示。
    void showEvent(QShowEvent *event) override;

private slots:
    void onRefineClicked();
    void onUndoClicked();
    void onResetClicked();
    void onApplyRefinedClicked();
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);
    // B-L3：精修页以前没有进度指示，ViTMatte 一帧要跑几秒到几十秒，
    // 界面只有一行“正在精修这帧…”干等。接桥的 taskProgress 事件更新进度条。
    void onBridgeEvent(const QString &name, const QJsonObject &data);

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void refreshModels();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    QSpinBox *m_frameSpin = nullptr;
    QComboBox *m_modelCombo = nullptr;
    QDoubleSpinBox *m_threshold = nullptr;
    QSpinBox *m_coreErode = nullptr;
    QSpinBox *m_outerDilate = nullptr;
    QCheckBox *m_despill = nullptr;
    QSpinBox *m_despillStrength = nullptr;
    QSpinBox *m_feather = nullptr;
    QSpinBox *m_blurRadius = nullptr;
    QSpinBox *m_shrinkExpand = nullptr;
    ActionButton *m_refineButton = nullptr;
    ActionButton *m_undoButton = nullptr;
    ActionButton *m_resetButton = nullptr;
    ActionButton *m_applyButton = nullptr;  // B1：把精修结果应用到导出
    TaskProgress *m_progress = nullptr;  // B-L3：精修进度指示
    QLabel *m_statusLabel = nullptr;
    int m_pendingRequest = -1;
    QString m_pendingAction;
};

