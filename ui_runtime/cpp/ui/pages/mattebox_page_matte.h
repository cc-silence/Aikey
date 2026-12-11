#pragma once

// 抠像页：MatAnyone2 出前景 + alpha。实现见 mattebox_page_matte.cpp。
// 第 3 轮（CC 2026-12-10）：开始按钮搬到时间轴行最右（绿色大按钮，
// 跑起来变暂停/取消），预览切换搬到查看器顶栏，右边不再有“预览”卡，
// 工具栏那行（开始/停止/导出日志）整个拿掉：停止走时间轴的“取消”，
// 导出日志走查看器顶栏。快捷键 Ctrl+R 开始抠像。

#include "mattebox_project.h"
#include "mattebox_compare_viewer.h"
#include "mattebox_timeline_bar.h"
#include "mattebox_page_switch.h"
#include "mattebox_task_bar.h"
#include "../controls/action_button.h"
#include "../controls/markdown_view.h"
#include "../controls/option_select.h"
#include "../controls/scale_slider.h"
#include <QJsonArray>
#include <QLabel>
#include "../controls/task_progress.h"

// 抠像页：MatAnyone 2 时间抠像。参数名见 docs/SPEC，默认值 5060 Ti 推荐。

class MatteboxBridgeClient;
class SegmentedControl;

class MattePage final : public QWidget {
    Q_OBJECT
public:
    explicit MattePage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent = nullptr);
    // 模型下载完主窗口调它立刻刷新下拉（并发短查询，任务跑着也能刷）。
    void refreshModels();

public slots:
    // F12（渲染）从主窗口调进来：和点时间轴的“开始抠像”同一个动作。
    void requestStart() { onMatteClicked(); }

signals:
    // 没装模型时提示行里的“打开模型管理”按钮点的：主窗口接住开弹窗。
    void openModelManagerRequested();
    // 视频/图片序列拖到大画面上：主窗口接住，切到导入页导入。
    void importFileRequested(const QStringList &paths);

private slots:
    void onPresetChanged(int index);
    void onMatteClicked();
    void onPauseClicked();
    void onResumeClicked();
    void onPauseFinished(bool ok, const QJsonObject &payload);
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);
    void onBridgeEvent(const QString &name, const QJsonObject &data);
    void onViewChanged(int index);
    void onTimelineFrameChanged(int frame);
    void onTimelineRangeChanged(int inFrame, int outFrame);
    void onExportLogClicked();
    // 竖工具栏切模式：画笔 / trimap / 橡皮画进遮罩，手形 / 放大镜是
    // 查看工具；套索 / 框选 / 取色笔在抠像页未接通，工具栏里是置灰的。
    void onToolChanged(const QString &id);
    // 画笔一笔松开：把遮罩存盘（trimap_overlay_%04d.png），精修页
    // 读回来叠到 trimap 上。
    void onTrimapChanged();

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void loadPresets();
    void applyPreset(const QJsonObject &preset);
    // 按视图（原片/前景/Alpha/合成）换 B 显示的图片：从工程里的
    // 前景/alpha 序列取当前帧；没跑出结果时 B 留空，查看器显示“还没有结果”。
    void updateResultPreview();
    // 快捷键改视图/通道时走这里：切查看器 + 刷新 B 预览。
    void setView(int index);
    void setChannel(int channel);
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    int m_segmentBase = 0;  // 导入时截取段在原片里的起始帧：时间轴的
                            // 入/出点是段内帧号，抠像发给桥的是绝对帧号，
                            // 绝对 = 段内 + m_segmentBase。
    OptionSelect *m_presetCombo = nullptr;
    QJsonArray m_presets;  // B7：从桥的 getDefaults 读来的预设，别在界面
                           // 里另写一份硬编码，否则两边迟早漂移。
    OptionSelect *m_modelCombo = nullptr;
    // 参数行都是 PageShared 的公用滑条（makeSliderRow）：两段式——
    // 上行标签+数值、中间细滑条通栏、下行最小/最大值小字。
    // 平滑强度是 0-100 的滑条，存取时 /100 换算成 0.00-1.00。
    ScaleSlider *m_warmup = nullptr;
    ScaleSlider *m_erode = nullptr;
    ScaleSlider *m_dilate = nullptr;
    OptionSelect *m_maxSizeCombo = nullptr;
    ScaleSlider *m_memoryFrames = nullptr;
    PageShared::Switch *m_longTerm = nullptr;
    ScaleSlider *m_anchorEvery = nullptr;
    PageShared::Switch *m_temporalSmooth = nullptr;
    ScaleSlider *m_smoothStrength = nullptr;
    ScaleSlider *m_deflicker = nullptr;
    // 界面重设计：中间大画面（默认 A/B 擦除）+ 底部时间轴 + 右边卡片。
    PageShared::CompareViewer *m_viewer = nullptr;
    PageShared::TimelineBar *m_timeline = nullptr;
    QWidget *m_modelHint = nullptr;  // 没装模型时的提示行（不是模型条目）
    // 停止 + 导出日志：工具栏那行拿掉了，但停止逻辑还在 MatteTaskBar
    // 里（不占布局、隐藏着）：时间轴的“取消”按钮调它的 requestStop()，
    // 走同一条停止协议；导出日志走查看器顶栏的按钮。
    MatteTaskBar *m_taskBar = nullptr;
    TaskProgress *m_progress = nullptr;
    QLabel *m_statusLabel = nullptr;
    MarkdownView *m_outputView = nullptr;
    int m_pendingRequest = -1;
    int m_modelsRequest = -1;  // 读模型列表的并发查询 id（不占任务位）
    QString m_pendingAction;
};
