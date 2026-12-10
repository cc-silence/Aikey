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

private:
    void setBusy(bool busy);
    void importVideo(const QString &path);
    void loadParams();
    void saveParams();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    PreviewLabel *m_preview = nullptr;
    MarkdownView *m_infoView = nullptr;
    QComboBox *m_proxyCombo = nullptr;
    QSpinBox *m_startFrame = nullptr;
    QSpinBox *m_endFrame = nullptr;
    ActionButton *m_chooseButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    int m_pendingRequest = -1;
};

