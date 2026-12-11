// 导出页：PNG/EXR 序列、ProRes、MP4 预览。实现见 mattebox_page_export.cpp。

#pragma once

#include "mattebox_project.h"
#include "mattebox_compare_viewer.h"
#include "mattebox_timeline_bar.h"
#include "../controls/action_button.h"
#include "../controls/check_box.h"
#include "../controls/markdown_view.h"
#include "../controls/number_input.h"
#include "../controls/option_select.h"
#include "../controls/scale_slider.h"
#include "../controls/text_input.h"
#include <QLabel>

// 导出页：PNG / EXR / ProRes 4444 / MP4 预览。
// EXR 压缩 10 种全有，默认 ZIP；DWAA/DWAB 才显示质量滑杆。

class MatteboxBridgeClient;
class MatteTaskBar;
class TaskProgress;

class ExportPage final : public QWidget {
    Q_OBJECT
public:
    explicit ExportPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                        QWidget *parent = nullptr);

signals:
    // 没装模型时提示行里的“打开模型管理”按钮点的：主窗口接住开弹窗。
    void openModelManagerRequested();
    // 大画面上拖进来的文件：主窗口接住，先切到导入页再导。
    void importFileRequested(const QStringList &paths);

private slots:
    void onFormatChanged(int index);
    void onCompressionChanged(int index);
    void onChooseDirClicked();
    void onExportClicked();
    void onOpenFolderClicked();
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);
    // 导出跑起来时桥发的 taskProgress 事件：进度条从不定进度切到百分比。
    void onBridgeEvent(const QString &name, const QJsonObject &data);
    void onViewChanged(int index);
    void onTimelineFrameChanged(int frame);
    void onExportLogClicked();
    // 时间轴入/出点改了：记进工程的处理范围（rangeIn/rangeOut），
    // 导出只导这段；各页共用同一个范围。
    void onTimelineRangeChanged(int inFrame, int outFrame);

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void refreshCompressions();
    // 帧率小数读写：框里是模板 TextInput + 小数校验（模板没有
    // 小数数字框，NumberInput 只能整数，23.976 会被取整）。
    double fpsValue(bool *ok = nullptr) const;
    void setFpsValue(double fps);
    // 按视图换 B 显示的图片：前景/alpha 序列取当前帧。
    void updateResultPreview();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    // 界面重设计：中间大画面（默认 A/B 擦除）+ 底部时间轴 + 右边卡片。
    PageShared::CompareViewer *m_viewer = nullptr;
    PageShared::TimelineBar *m_timeline = nullptr;
    MatteTaskBar *m_taskBar = nullptr;  // 只留逻辑（停止 + 导出日志），不占布局
    TaskProgress *m_progress = nullptr;  // 导出进度条（跑起来才显示百分比）
    OptionSelect *m_formatCombo = nullptr;
    OptionSelect *m_bitDepthCombo = nullptr;
    OptionSelect *m_compressionCombo = nullptr;
    ScaleSlider *m_dwaQuality = nullptr;
    QLabel *m_dwaValueLabel = nullptr;  // DWAA 质量滑条行的当前值
    TextInput *m_outDirEdit = nullptr;
    TextInput *m_prefixEdit = nullptr;
    TextInput *m_fpsEdit = nullptr;  // 帧率可输小数（23.976/29.97）
    CheckBox *m_fgCheck = nullptr;
    CheckBox *m_alphaCheck = nullptr;
    CheckBox *m_previewCheck = nullptr;
    QLabel *m_statusLabel = nullptr;
    // 导出结果说明：平时隐藏（别一直占地方挤查看器），导出完才显示。
    MarkdownView *m_outputView = nullptr;
    int m_pendingRequest = -1;
    QString m_pendingAction;
    // C-M7：上次导出实际用的子文件夹（<输出目录>/<视频文件名>/），
    // 成功提示和“打开文件夹”都用它，别给父目录。
    QString m_lastOutDir;
    // C-M5：用户有没有手动改过帧率。没改过就跟原片（loadParams 时按
    // 原片帧率设值，不存档）；改过才存，下次沿用改过的值。
    bool m_fpsUserEdited = false;
};
