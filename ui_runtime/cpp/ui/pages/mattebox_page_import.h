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

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private slots:
    void onChooseClicked();
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);
    void onTimelineFrameChanged(int frame);

private:
    void setBusy(bool busy);
    void importVideo(const QString &path);
    void loadParams();
    void saveParams();
    // 把 m_project 里已导入的视频显示出来（首帧预览 + 信息区）。
    // 导入成功回包时调一次；构造时如果工程里已有视频也调一次——
    // 切页会销毁本页重建，不调的话切回来就只剩“还没有导入视频”。
    void showImportedVideo();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    // 界面重设计：中间大画面（默认 A/B 擦除，B 是导入的第一帧）+ 底部时间轴 + 右边卡片。
    PageShared::CompareViewer *m_preview = nullptr;
    PageShared::TimelineBar *m_timeline = nullptr;
    MarkdownView *m_infoView = nullptr;
    QComboBox *m_proxyCombo = nullptr;
    QSpinBox *m_startFrame = nullptr;
    QSpinBox *m_endFrame = nullptr;
    ActionButton *m_chooseButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    int m_pendingRequest = -1;
};

