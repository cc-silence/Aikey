// 粗选页：第一帧打前景/背景点，SAM2 跟踪出 mask。实现见 mattebox_page_select.cpp。

#pragma once

#include "mattebox_project.h"
#include "mattebox_compare_viewer.h"
#include "mattebox_timeline_bar.h"
#include "../controls/action_button.h"
#include "../controls/check_box.h"
#include "../controls/number_input.h"
#include "../controls/option_select.h"
#include <QLabel>

// 粗选页：SAM2 点选 + 跟踪。工具栏里前景点/背景点两个按钮切极性，
// 画面上点一下就落点（左键按选的打，右键打另一种），也可拖框。
// 快捷键 Ctrl+R 开始跟踪（按 MatteboxShortcuts 登记表，不硬编码）。

class MatteboxBridgeClient;
class MatteTaskBar;
class ScaleSlider;
class QShowEvent;
class QListWidget;

class SelectPage final : public QWidget {
    Q_OBJECT
public:
    explicit SelectPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                        QWidget *parent = nullptr);
    // 模型下载完主窗口调它立刻刷新下拉（并发短查询，任务跑着也能刷）。
    void refreshModels();

signals:
    // 没装模型时提示行里的“打开模型管理”按钮点的：主窗口接住开弹窗。
    void openModelManagerRequested();
    // 视频/图片序列拖到大画面上：主窗口接住，切到导入页导入。
    void importFileRequested(const QStringList &paths);

protected:
    // R13-1：每次切回这页，按当前工程把打点帧的上限和提示刷新一遍——
    // 换了视频/截了范围之后，旧的上限和提示都是错的。
    void showEvent(QShowEvent *event) override;

private slots:
    void onPointClicked(const QPoint &pos, bool foreground);
    void onDeletePointClicked();
    void onClearPointsClicked();
    void onTrackClicked();
    void onResetClicked();
    void onFrameChanged(int frame);
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);
    void onTimelineFrameChanged(int frame);
    // 视图切换：0 看原片，1/2/3 看跟踪出的 mask（没跑出 mask 时提示，别画假图）。
    void onViewChanged(int index);
    void onExportLogClicked();
    // 竖工具栏切工具：前景点 / 背景点切打点极性，框选 / 手形 / 放大镜切画布模式。
    void onToolChanged(const QString &id);
    // 画布上拖框选完了：把矩形填进框选的 4 个数字框。
    void onMarqueeSelected(const QRect &rect);

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void savePoints();
    void loadPoints();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    // 界面重设计：打点画布换成 CompareViewer（单窗口看原片打点，
    // 视图切到“遮罩”能看跟踪出的 mask；A/B 擦除在抠像/精修页）。
    PageShared::CompareViewer *m_preview = nullptr;
    PageShared::TimelineBar *m_timeline = nullptr;
    MatteTaskBar *m_taskBar = nullptr;  // 只留逻辑（停止 + 导出日志），不占布局
    QWidget *m_modelHint = nullptr;  // 没装模型时的提示行（不是模型条目）
    OptionSelect *m_modelCombo = nullptr;
    QListWidget *m_pointsList = nullptr;
    NumberInput *m_frameSpin = nullptr;  // 打点帧：跟丢了在丢的那帧补点
    NumberInput *m_boxX1 = nullptr;
    NumberInput *m_boxY1 = nullptr;
    NumberInput *m_boxX2 = nullptr;
    NumberInput *m_boxY2 = nullptr;
    // 阈值是小数：用公用滑条行（makeSliderRow）+ 格式回调显示 v/100.0，
    // 不再用 NumberInput ×100 那套换算（两页各写一份是重复代码）。
    ScaleSlider *m_threshold = nullptr;
    CheckBox *m_fillHole = nullptr;
    CheckBox *m_nonOverlap = nullptr;
    OptionSelect *m_directionCombo = nullptr;
    QLabel *m_statusLabel = nullptr;
    QList<QPoint> m_fgPoints;
    QList<QPoint> m_bgPoints;
    int m_pendingRequest = -1;
    int m_modelsRequest = -1;  // 读模型列表的并发查询 id（不占任务位）
    QString m_pendingAction;
};
