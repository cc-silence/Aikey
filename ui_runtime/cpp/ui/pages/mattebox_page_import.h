// 导入页：选视频、抽帧。实现见 mattebox_page_import.cpp。

#pragma once

#include "mattebox_project.h"
#include "mattebox_compare_viewer.h"
#include "mattebox_timeline_bar.h"
#include "../controls/action_button.h"
#include "../controls/number_input.h"
#include "../controls/option_select.h"
#include <QLabel>

// 导入页：拖入 / 选择视频，看第一帧和基本信息。
// 快捷键 Ctrl+O 选择视频（按 MatteboxShortcuts 登记表，不硬编码）。

class MatteboxBridgeClient;
class MatteTaskBar;
class QDragEnterEvent;
class QDropEvent;

class ImportPage final : public QWidget {
    Q_OBJECT
public:
    explicit ImportPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                        QWidget *parent = nullptr);
    // 主窗口 Ctrl+O / 文件菜单：切到导入页后直接弹选文件。
    void requestChooseVideo() { onChooseClicked(); }

signals:
    // “去粗选页打点”按钮点的：主窗口接住切到粗选页
    // （和粗选页 openModelManagerRequested 同款做法）。
    void goSelectPageRequested();

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private slots:
    void onChooseClicked();
    void onChooseSequenceClicked();
    // 竖工具栏的动作（工具栏只发 id，动作在这里接）：
    // 序列识别、打开素材文件夹、清除已导入素材。
    void onDetectSequenceClicked();
    void onOpenMaterialFolderClicked();
    void onClearMaterialClicked();
    void onExportLogClicked();
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);
    void onTimelineFrameChanged(int frame);
    // 时间轴入/出点改了：记进工程的处理范围（rangeIn/rangeOut），
    // 各页共用；卡片里的开始帧/结束帧是导入时截的原片范围，别混。
    void onTimelineRangeChanged(int inFrame, int outFrame);
    // 拖放处理（页面 dropEvent 和大画面 fileDropped 都走这里）：
    // 视频、图片序列文件夹、多张图片都接；在线网址明说导不了。
    void handleDroppedPaths(const QStringList &paths);

private:
    void setBusy(bool busy);
    // sequenceFiles：一串图片文件（拖了多个图片进来时当序列帧导）；
    // path 是文件夹时也当序列帧导（桥按文件夹里的 PNG/JPG 排序取帧）。
    void importVideo(const QString &path, const QStringList &sequenceFiles = {});
    void loadParams();
    void saveParams();
    // 把 m_project 里已导入的视频显示出来（首帧预览 + 信息行）。
    // 导入成功回包时调一次；构造时如果工程里已有视频也调一次——
    // 切页会销毁本页重建，不调的话切回来就只剩“还没有导入视频”。
    void showImportedVideo(bool resetRange = false);
    // 导入后把代理/截取范围锁住（改了请重新导入）；清除素材时再解开。
    void setImportOptionsEnabled(bool enabled);
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    // 界面重设计：中间大画面（单窗口，只看导入的第一帧）+ 底部时间轴
    // + 右边卡片。导入信息只占一行小字（文件名 · 分辨率 · 帧率 ·
    // 帧数 · 时长），不再留一个大灰框占地方；旁边是“去粗选页打点”按钮。
    PageShared::CompareViewer *m_preview = nullptr;
    PageShared::TimelineBar *m_timeline = nullptr;
    MatteTaskBar *m_taskBar = nullptr;  // 只留逻辑（停止 + 导出日志），不占布局
    QLabel *m_importLine = nullptr;
    QLabel *m_videoInfo = nullptr;     // 视频卡：编码 / 时长 / 大小 / 路径
    QLabel *m_sequenceInfo = nullptr;  // 视频卡：序列识别结果（帧数 / 首尾号 / 缺帧）
    ActionButton *m_goSelectButton = nullptr;
    OptionSelect *m_proxyCombo = nullptr;
    NumberInput *m_startFrame = nullptr;
    NumberInput *m_endFrame = nullptr;
    QLabel *m_statusLabel = nullptr;
    int m_pendingRequest = -1;
};
