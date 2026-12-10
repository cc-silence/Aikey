#pragma once

// 粗选页：第一帧打前景/背景点，SAM2 跟踪出 mask。实现见 mattebox_page_select.cpp。

#include "mattebox_page_shared.h"

// 粗选页：SAM2 点选 + 跟踪。左键前景点，右键背景点，也可拖框。
// 快捷键 Ctrl+R 开始跟踪。

class MatteboxBridgeClient;
class QShowEvent;

class SelectPage final : public QWidget {
    Q_OBJECT
public:
    explicit SelectPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                        QWidget *parent = nullptr);

signals:
    // 没装模型时提示行里的“打开模型管理”按钮点的：主窗口接住开弹窗。
    void openModelManagerRequested();

protected:
    // R13-1：每次切回这页，按当前工程把打点帧的上限和提示刷新一遍——
    // 换了视频/截了范围之后，旧的上限和提示都是错的。
    void showEvent(QShowEvent *event) override;

private slots:
    void onPointClicked(const QPoint &pos, bool foreground);
    void onAddPointClicked();
    void onClearPointsClicked();
    void onTrackClicked();
    void onResetClicked();
    void onFrameChanged(int frame);
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);
    void onTimelineFrameChanged(int frame);
    // 视图切换：0 看原片，1/2/3 看跟踪出的 mask（没跑出 mask 时提示，别画假图）。
    void onViewChanged(int index);

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void savePoints();
    void loadPoints();
    void refreshModels();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    // 界面重设计：打点画布换成 CompareViewer（单窗口看原片打点，
    // 视图切到“遮罩”能看跟踪出的 mask；A/B 擦除在抠像/精修页）。
    PageShared::CompareViewer *m_preview = nullptr;
    PageShared::TimelineBar *m_timeline = nullptr;
    QWidget *m_modelHint = nullptr;  // 没装模型时的提示行（不是模型条目）
    OptionSelect *m_modelCombo = nullptr;
    QListWidget *m_pointsList = nullptr;
    NumberInput *m_frameSpin = nullptr;  // 打点帧：跟丢了在丢的那帧补点
    NumberInput *m_pointX = nullptr;
    NumberInput *m_pointY = nullptr;
    NumberInput *m_boxX1 = nullptr;
    NumberInput *m_boxY1 = nullptr;
    NumberInput *m_boxX2 = nullptr;
    NumberInput *m_boxY2 = nullptr;
    // 第 4 轮：模板没有小数 NumberInput，阈值用 NumberInput ×100
    // （框里 50 表示 0.50），存取时 /100 换算，见 .cpp。
    NumberInput *m_threshold = nullptr;
    CheckBox *m_fillHole = nullptr;
    CheckBox *m_nonOverlap = nullptr;
    OptionSelect *m_directionCombo = nullptr;
    ActionButton *m_trackButton = nullptr;
    ActionButton *m_resetButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    QList<QPoint> m_fgPoints;
    QList<QPoint> m_bgPoints;
    int m_pendingRequest = -1;
    QString m_pendingAction;
};

