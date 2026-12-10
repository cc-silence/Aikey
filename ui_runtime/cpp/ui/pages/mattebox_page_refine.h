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

signals:
    // 没装模型时提示行里的“打开模型管理”按钮点的：主窗口接住开弹窗。
    void openModelManagerRequested();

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
    void onViewChanged(int index);
    void onTimelineFrameChanged(int frame);

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void refreshModels();
    // 按关键帧换查看器：A 是那帧的原片，B 是那帧的 alpha（精修版优先）。
    void updateViewerForFrame();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    // 界面重设计：中间大画面（默认 A/B 擦除）+ 底部时间轴 + 右边卡片。
    PageShared::CompareViewer *m_viewer = nullptr;
    PageShared::TimelineBar *m_timeline = nullptr;
    QWidget *m_modelHint = nullptr;  // 没装模型时的提示行（不是模型条目）
    NumberInput *m_frameSpin = nullptr;
    OptionSelect *m_modelCombo = nullptr;
    // 第 4 轮：模板没有小数 NumberInput，阈值用 NumberInput ×100
    // （框里 50 表示 0.50），存取时 /100 换算，见 .cpp。
    NumberInput *m_threshold = nullptr;
    NumberInput *m_coreErode = nullptr;
    NumberInput *m_outerDilate = nullptr;
    CheckBox *m_despill = nullptr;
    NumberInput *m_despillStrength = nullptr;
    NumberInput *m_feather = nullptr;
    NumberInput *m_blurRadius = nullptr;
    NumberInput *m_shrinkExpand = nullptr;
    ActionButton *m_refineButton = nullptr;
    ActionButton *m_undoButton = nullptr;
    ActionButton *m_resetButton = nullptr;
    ActionButton *m_applyButton = nullptr;  // B1：把精修结果应用到导出
    TaskProgress *m_progress = nullptr;  // B-L3：精修进度指示
    QLabel *m_statusLabel = nullptr;
    int m_pendingRequest = -1;
    QString m_pendingAction;
};

