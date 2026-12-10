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

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void savePoints();
    void loadPoints();
    void refreshModels();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    PreviewLabel *m_preview = nullptr;
    QComboBox *m_modelCombo = nullptr;
    QListWidget *m_pointsList = nullptr;
    QSpinBox *m_frameSpin = nullptr;  // 打点帧：跟丢了在丢的那帧补点
    QSpinBox *m_pointX = nullptr;
    QSpinBox *m_pointY = nullptr;
    QSpinBox *m_boxX1 = nullptr;
    QSpinBox *m_boxY1 = nullptr;
    QSpinBox *m_boxX2 = nullptr;
    QSpinBox *m_boxY2 = nullptr;
    QDoubleSpinBox *m_threshold = nullptr;
    QCheckBox *m_fillHole = nullptr;
    QCheckBox *m_nonOverlap = nullptr;
    QComboBox *m_directionCombo = nullptr;
    ActionButton *m_trackButton = nullptr;
    ActionButton *m_resetButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    QList<QPoint> m_fgPoints;
    QList<QPoint> m_bgPoints;
    int m_pendingRequest = -1;
    QString m_pendingAction;
};

