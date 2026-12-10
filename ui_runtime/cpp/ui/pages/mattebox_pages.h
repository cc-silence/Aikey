// MatteBox Phase 1：5 个抠像页（导入 / 粗选 / 抠像 / 精修 / 导出）。
//
// 界面规矩（CC 已定）：
// - 全部中文。参数名用中文做主标签，英文放括号里小字，例如“预热帧数（warmup）”；
//   模型名（SAM2 / MatAnyone2）、格式名（EXR / ProRes / PNG）是专有名词，保留英文。
// - 每个参数都有 tooltip：写清是干嘛的、调大调小会怎样、范围是多少。
//   CC 是手动抠像大师，tooltip 只写参数作用和范围，不从头科普 trimap、alpha 这些概念。
// - 默认值按 5060 Ti 推荐值选好，不改也能跑出能用的结果；所有参数都能调，
//   不藏起来，不只有“一键傻瓜”模式；预设（1080p 快速 / 1080p 画质 / 4K 代理 / 存档）
//   套完还能再单项改。
// - 每一步都有预览；跑任务有进度、当前帧、停止按钮；跑完有明确提示；
//   出错写中文，怎么修写清楚；能撤销、能重置、参数改了自动保存，下次打开还是上次的值。
// - 每个页的工具栏里都有“停止”和“导出日志”两个按钮（见 mattebox_task_bar.h）：
//   停止是 CC 2026-12-10 决定的真实停止按钮（停了导航解开，能切页）；
//   导出日志只导这个窗口的出错日志，没有就提示、不导空文件。
// - 没接通的按钮置灰 + tooltip 写清为什么，不做点了没反应的假按钮。
// - 模板规矩：页面只是 QWidget 子类，由 MatteBoxMainWindow 按需 new 出来、
//   切换时销毁；页面不自建窗口壳，不自己起桥进程，业务一律走
//   MatteboxBridgeClient（唯一的桥 owner，由主窗口持有）。
// - 按钮用模板的 ActionButton（QAction 驱动），输出区用 MarkdownView；
//   直接 new QPushButton / QTextEdit / QMenu 是构建错误。
// - 第 6 页“模板演示”是模板原样文件浏览器（FilesPage），不在这个文件里，
//   由 MatteBoxMainWindow 直接建。

#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPixmap>
#include <QSharedPointer>
#include <QWidget>

class MatteboxBridgeClient;
class QListWidget;
class QComboBox;
class QSpinBox;
class QDoubleSpinBox;
class QCheckBox;
class QSlider;
class QLineEdit;
class QProgressBar;
class ActionButton;
class MarkdownView;
class QAction;
class QMouseEvent;

// 跨页共享的工程状态：主窗口持有，5 个页共用一个指针。
// 视频、mask、前景/alpha 序列的路径都在这里，页之间不互相传参。
struct MatteBoxProject {
    QString videoPath;      // 原片
    QString firstFramePath; // 导入页抽的第一帧（粗选打点预览用）
    QString frameDir;       // 解出的帧文件夹（SAM2 跟踪用）
    QString maskPath;       // 第一帧 mask（粗选导出，抠像输入）
    QString fgPattern;      // 前景序列，如 results/fg_%04d.png
    QString alphaPattern;   // alpha 序列，如 results/alpha_%04d.png
    QString outDir;         // 导出目录
    QString prefix = QStringLiteral("clip");
    QString lastAlphaPath;  // 精修页：最近一次精修出的 alpha
    QString undoAlphaPath;  // 精修页：精修前备份的旧 alpha（.bak），撤销用。
                            // 放这里而不是 RefinePage 的成员里：切页会销毁
                            // 页面，成员就丢了，备份文件还在磁盘上却没人认。
    double fps = 25.0;
    int width = 0;
    int height = 0;
    int frames = 0;      // 解出来的帧数（不是原片总帧数）
    int startFrame = 0;  // R13-1：导入时截的起始帧（原片帧号）；0 = 从头开始。
                         // 帧文件夹里的 frame_0000.png 就是原片第 startFrame 帧，
                         // 粗选/精修页的帧号都是从 0 开始数截取段里的帧。
    int endFrame = -1;   // R13-1：导入时截的结束帧（原片帧号）；-1 = 到结尾。
};
using MatteBoxProjectPtr = QSharedPointer<MatteBoxProject>;

// 可点预览图：左键前景点，右键背景点。只负责打点和画点，
// 不自己跑模型；点存在 SelectPage 的列表里。
class PreviewLabel final : public QLabel {
    Q_OBJECT
public:
    explicit PreviewLabel(QWidget *parent = nullptr);
    // points 是原图坐标；label 内部按显示缩放换算。
    void setPoints(const QList<QPoint> &fg, const QList<QPoint> &bg);
    void setImageSize(const QSize &size);
    // 存一份 pixmap 备用：Qt 6 的 QLabel::pixmap() 返回值形式因版本而异，
    // 打点换算直接用这里存的 pixmap，不依赖它。
    void setPreviewPixmap(const QPixmap &pix);
signals:
    // pos 是原图坐标，foreground=true 是左键前景点，false 是右键背景点。
    void pointClicked(const QPoint &pos, bool foreground);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    QList<QPoint> m_fg;
    QList<QPoint> m_bg;
    QSize m_imageSize;
    QPixmap m_pix;
};

// 导入页：拖入 / 选择视频，看第一帧和基本信息。
// 快捷键 Ctrl+O 选择视频。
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

// 粗选页：SAM2 点选 + 跟踪。左键前景点，右键背景点，也可拖框。
// 快捷键 Ctrl+R 开始跟踪。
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

// 抠像页：MatAnyone 2 时间抠像。参数名见 docs/SPEC，默认值 5060 Ti 推荐。
// 快捷键 Ctrl+R 开始抠像。
class MattePage final : public QWidget {
    Q_OBJECT
public:
    explicit MattePage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent = nullptr);

private slots:
    void onPresetChanged(int index);
    void onMatteClicked();
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);
    void onBridgeEvent(const QString &name, const QJsonObject &data);

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void refreshModels();
    void loadPresets();
    void applyPreset(const QJsonObject &preset);
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    QComboBox *m_presetCombo = nullptr;
    QJsonArray m_presets;  // B7：从桥的 getDefaults 读来的预设，别在界面
                           // 里另写一份硬编码，否则两边迟早漂移。
    QComboBox *m_modelCombo = nullptr;
    QSpinBox *m_warmup = nullptr;
    QSpinBox *m_erode = nullptr;
    QSpinBox *m_dilate = nullptr;
    QComboBox *m_maxSizeCombo = nullptr;
    QSpinBox *m_memoryFrames = nullptr;
    QCheckBox *m_longTerm = nullptr;
    QSpinBox *m_anchorEvery = nullptr;
    QCheckBox *m_temporalSmooth = nullptr;
    QDoubleSpinBox *m_smoothStrength = nullptr;
    QSpinBox *m_deflicker = nullptr;
    QComboBox *m_previewCombo = nullptr;
    ActionButton *m_matteButton = nullptr;
    // 停止 + 导出日志在工具栏的 MatteTaskBar 里（mattebox_task_bar.h），
    // 不是这里的取消按钮：以前的 m_cancelButton 是置灰的 Phase 2 占位，
    // CC 2026-12-10 决定加真实停止按钮后由 MatteTaskBar 接替。
    QProgressBar *m_progress = nullptr;
    QLabel *m_statusLabel = nullptr;
    MarkdownView *m_outputView = nullptr;
    int m_pendingRequest = -1;
    QString m_pendingAction;
};

// 精修页：ViTMatte，只对关键帧用。对比前后、撤销、重置都有。
class RefinePage final : public QWidget {
    Q_OBJECT
public:
    explicit RefinePage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                        QWidget *parent = nullptr);

protected:
    // R13-1：同 SelectPage，每次切回按当前工程刷新关键帧上限和提示。
    void showEvent(QShowEvent *event) override;

private slots:
    void onRefineClicked();
    void onUndoClicked();
    void onResetClicked();
    void onApplyRefinedClicked();
    void onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload);

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void refreshModels();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    QSpinBox *m_frameSpin = nullptr;
    QComboBox *m_modelCombo = nullptr;
    QDoubleSpinBox *m_threshold = nullptr;
    QSpinBox *m_coreErode = nullptr;
    QSpinBox *m_outerDilate = nullptr;
    QCheckBox *m_despill = nullptr;
    QSpinBox *m_despillStrength = nullptr;
    QSpinBox *m_feather = nullptr;
    QSpinBox *m_blurRadius = nullptr;
    QSpinBox *m_shrinkExpand = nullptr;
    ActionButton *m_refineButton = nullptr;
    ActionButton *m_undoButton = nullptr;
    ActionButton *m_resetButton = nullptr;
    ActionButton *m_applyButton = nullptr;  // B1：把精修结果应用到导出
    QLabel *m_statusLabel = nullptr;
    int m_pendingRequest = -1;
    QString m_pendingAction;
};

// 导出页：PNG / EXR / ProRes 4444 / MP4 预览。
// EXR 压缩 10 种全有，默认 ZIP；DWAA/DWAB 才显示质量滑杆。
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

private:
    void setBusy(bool busy);
    void loadParams();
    void saveParams();
    void refreshCompressions();
    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    QComboBox *m_formatCombo = nullptr;
    QComboBox *m_bitDepthCombo = nullptr;
    QComboBox *m_compressionCombo = nullptr;
    QSlider *m_dwaQuality = nullptr;
    QLabel *m_dwaLabel = nullptr;
    QLineEdit *m_outDirEdit = nullptr;
    QLineEdit *m_prefixEdit = nullptr;
    QSpinBox *m_fpsSpin = nullptr;
    QCheckBox *m_fgCheck = nullptr;
    QCheckBox *m_alphaCheck = nullptr;
    QCheckBox *m_previewCheck = nullptr;
    ActionButton *m_exportButton = nullptr;
    ActionButton *m_openFolderButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    MarkdownView *m_outputView = nullptr;
    int m_pendingRequest = -1;
    QString m_pendingAction;
};
