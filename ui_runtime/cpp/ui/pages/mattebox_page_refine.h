// 精修页：ViTMatte 修 alpha，去溢色、撤销。实现见 mattebox_page_refine.cpp。

#pragma once

#include "mattebox_project.h"
#include "mattebox_compare_viewer.h"
#include "mattebox_timeline_bar.h"
#include "../controls/action_button.h"
#include "../controls/check_box.h"
#include "../controls/number_input.h"
#include "../controls/option_select.h"
#include <QLabel>
#include "../controls/task_progress.h"

// 精修页：ViTMatte，只对关键帧用。对比前后、撤销、重置都有。

class MatteboxBridgeClient;
class MatteTaskBar;
class ScaleSlider;
class QShowEvent;

class RefinePage final : public QWidget {
    Q_OBJECT
public:
    explicit RefinePage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                        QWidget *parent = nullptr);
    // 模型下载完主窗口调它立刻刷新下拉（并发短查询，任务跑着也能刷）。
    void refreshModels();

signals:
    // 没装模型时提示行里的“打开模型管理”按钮点的：主窗口接住开弹窗。
    void openModelManagerRequested();
    // 大画面上拖进来的文件：主窗口接住，先切到导入页再导。
    void importFileRequested(const QStringList &paths);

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
    void onExportLogClicked();
    // 竖工具栏切工具：边缘画笔 / trimap / 橡皮画进遮罩，手形 / 放大镜
    // 是查看工具；取色笔 / 细节修复本版未接通，置灰。
    void onToolChanged(const QString &id);
    // 画笔一笔松开：把遮罩存盘（trimap_overlay_%04d.png），精修时叠上去。
    void onTrimapChanged();
    // 取色笔点到的颜色（本版未接通：只显示在状态栏，不发去溢色参数）。
    void onEyedropperPicked(const QColor &color, const QPoint &pos);

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    // 按关键帧换查看器：A 是那帧的原片，B 是那帧的 alpha（精修版优先）。
    void updateViewerForFrame();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    // 界面重设计：中间大画面（默认 A/B 擦除）+ 底部时间轴 + 右边卡片。
    PageShared::CompareViewer *m_viewer = nullptr;
    PageShared::TimelineBar *m_timeline = nullptr;
    MatteTaskBar *m_taskBar = nullptr;  // 只留逻辑（停止 + 导出日志），不占布局
    QWidget *m_modelHint = nullptr;  // 没装模型时的提示行（不是模型条目）
    NumberInput *m_frameSpin = nullptr;
    OptionSelect *m_modelCombo = nullptr;
    // 连续值全部用公用滑条行（makeSliderRow），不再用 NumberInput
    // 各写一行（阈值 ×100 那套换算两页各写一份是重复代码）。
    ScaleSlider *m_threshold = nullptr;       // 0-100，显示 v/100.0
    ScaleSlider *m_coreErode = nullptr;       // 0-64 px
    ScaleSlider *m_outerDilate = nullptr;     // 0-64 px
    CheckBox *m_despill = nullptr;
    ScaleSlider *m_despillStrength = nullptr;  // 0-100
    ScaleSlider *m_feather = nullptr;          // 0-5 px
    ScaleSlider *m_blurRadius = nullptr;       // 0-5 px
    ScaleSlider *m_shrinkExpand = nullptr;     // -5 到 +5 px
    ScaleSlider *m_brushSlider = nullptr;      // 画笔粗细滑条（loadParams 要恢复它）
    TaskProgress *m_progress = nullptr;  // B-L3：精修进度指示
    QLabel *m_statusLabel = nullptr;
    int m_pendingRequest = -1;
    int m_modelsRequest = -1;  // 读模型列表的并发查询 id（不占任务位）
    QString m_pendingAction;
};
