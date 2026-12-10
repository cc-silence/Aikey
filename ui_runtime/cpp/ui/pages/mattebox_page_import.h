#pragma once

// 导入页：选视频、抽帧。实现见 mattebox_page_import.cpp。

#include "mattebox_page_shared.h"

// 导入页：拖入 / 选择视频，看第一帧和基本信息。
// 快捷键 Ctrl+O 选择视频。

class MatteboxBridgeClient;
class QDragEnterEvent;
class QDropEvent;

class ImportPage final : public QWidget {
    Q_OBJECT
public:
    explicit ImportPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                        QWidget *parent = nullptr);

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
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);
    void onTimelineFrameChanged(int frame);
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
    void showImportedVideo();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    // 界面重设计：中间大画面（默认 A/B 擦除，B 是导入的第一帧）+ 底部时间轴 + 右边卡片。
    // 导入信息只占一行小字（文件名 · 分辨率 · 帧率 · 帧数 · 时长），
    // 不再留一个大灰框占地方；旁边是“去粗选页打点”按钮。
    PageShared::CompareViewer *m_preview = nullptr;
    PageShared::TimelineBar *m_timeline = nullptr;
    QLabel *m_importLine = nullptr;
    ActionButton *m_goSelectButton = nullptr;
    OptionSelect *m_proxyCombo = nullptr;
    NumberInput *m_startFrame = nullptr;
    NumberInput *m_endFrame = nullptr;
    ActionButton *m_chooseButton = nullptr;
    ActionButton *m_sequenceButton = nullptr;  // “导入图片序列”：选文件夹
    QLabel *m_statusLabel = nullptr;
    int m_pendingRequest = -1;
};

