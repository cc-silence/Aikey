#pragma once

// 导出页：PNG/EXR 序列、ProRes、MP4 预览。实现见 mattebox_page_export.cpp。

#include "mattebox_page_shared.h"

// 导出页：PNG / EXR / ProRes 4444 / MP4 预览。
// EXR 压缩 10 种全有，默认 ZIP；DWAA/DWAB 才显示质量滑杆。

class MatteboxBridgeClient;

class ExportPage final : public QWidget {
    Q_OBJECT
public:
    explicit ExportPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                        QWidget *parent = nullptr);

private slots:
    void onFormatChanged(int index);
    void onCompressionChanged(int index);
    void onChooseDirClicked();
    void onExportClicked();
    void onOpenFolderClicked();
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);
    void onViewChanged(int index);
    void onTimelineFrameChanged(int frame);

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void refreshCompressions();
    // 按视图换 B 显示的图片：前景/alpha 序列取当前帧。
    void updateResultPreview();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    // 界面重设计：中间大画面（默认 A/B 擦除）+ 底部时间轴 + 右边卡片。
    PageShared::CompareViewer *m_viewer = nullptr;
    PageShared::TimelineBar *m_timeline = nullptr;
    OptionSelect *m_formatCombo = nullptr;
    OptionSelect *m_bitDepthCombo = nullptr;
    OptionSelect *m_compressionCombo = nullptr;
    ScaleSlider *m_dwaQuality = nullptr;
    QLabel *m_dwaLabel = nullptr;
    TextInput *m_outDirEdit = nullptr;
    TextInput *m_prefixEdit = nullptr;
    NumberInput *m_fpsSpin = nullptr;
    CheckBox *m_fgCheck = nullptr;
    CheckBox *m_alphaCheck = nullptr;
    CheckBox *m_previewCheck = nullptr;
    ActionButton *m_exportButton = nullptr;
    ActionButton *m_openFolderButton = nullptr;
    QLabel *m_statusLabel = nullptr;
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
