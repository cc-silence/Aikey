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
//   直接用原生按钮 / 文本编辑 / 菜单是构建错误。
// - 第 6 页“模板演示”是模板原样文件浏览器（FilesPage），不在这个文件里，
//   由 MatteBoxMainWindow 直接建。

#pragma once

// MatteBox 页面共享件：一页一文件后，5 个页共用的东西放这里。
// - MatteBoxProject：跨页共享的工程状态（主窗口持有，5 个页共用一个指针）。
// - PreviewLabel：可点预览图（粗选页打点用）。
// - PageShared：原来两个 .cpp 里各抄了一份的助手函数（makeButton /
//   settingsValue / labeledRow / bridgeErrorText / sendWithRetry，
//   第二份带 2 后缀），现在只有一份，5 个页都调它。
// - MatteTaskBar：5 个页工具栏里的“停止 + 导出日志”也在这个头文件里
//   顺带引进来（第 27 轮 Linux 首跑补：各页 .cpp 里 new MatteTaskBar，
//   却没人 include 它的头文件，编不过）。

#include "mattebox_task_bar.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPixmap>
#include <QString>
#include <QVariant>
#include <QHBoxLayout>

#include <functional>
#include <QSharedPointer>
#include <QWidget>

class MatteboxBridgeClient;
class QListWidget;
class QComboBox;
class QSpinBox;
class QDoubleSpinBox;
class QCheckBox;
class QSlider;
class QToolButton;
class QPushButton;
class QResizeEvent;
class QLineEdit;
class ActionButton;
class SegmentedControl;
class MarkdownView;
class QAction;
class QMouseEvent;
class QPaintEvent;
class QTimer;
#include <QGroupBox>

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
    double duration = 0; // 原片时长（秒）；导入页切走再切回要靠它恢复信息区。
    QString codec;       // 原片编码（如 h264）；同上，恢复显示用。
    QString warning;     // 桥回的导入提示（如超 10 秒建议先切段）；同上。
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


// 页面共享助手函数（原来 mattebox_pages.cpp / mattebox_pages_matte.cpp
// 各抄了一份，第二份带 2 后缀；现在统一在这里，只留一份）。
namespace PageShared {

// A-L1/B-S1/D-1：头文件以前只声明 3 个参数，定义却有 5 个
// （enabled、parent）——别的翻译单元按 3 参调它链接不过。
// 现在声明和定义一致，都是 5 个参数。
ActionButton *makeButton(QAction **actionOut, const QString &text,
                         const QString &tooltip, bool enabled,
                         QWidget *parent);
QVariant settingsValue(const QString &key, const QVariant &fallback);
void setSettingsValue(const QString &key, const QVariant &value);
QHBoxLayout *labeledRow(const QString &label, QWidget *control,
                        const QString &tooltip = QString());
QString bridgeErrorText(const QJsonObject &error);
void sendWithRetry(QWidget *owner, const std::function<int()> &trySend);

// ------------------------------------------------------------------ 界面重设计
// （CC 2026-12-10 晚上批准）：画面最大、参数进卡片、A/B 擦除是默认查看方式。
//
// - makeParamCard：右边参数面板的一张卡（一个功能一张卡，标题栏 +
//   圆角边框，卡和卡之间留空；标题前的勾可以收起/展开卡身）。
//   contentOut 是卡身里的布局，参数行往它里面加。
// - fillInstalledModels：模型下拉只列已下载的模型（CC 2026-12-10 确认）。
//   supported==false 或 installed==false 的一律不列；一个都没装返回 0，
//   页面要显示“未安装模型，去模型管理下载”的提示（makeModelHint），
//   而不是把未下载的模型列出来当可选条目。
// - makeModelHint：没装模型时的提示行（文字 + “打开模型管理”按钮，
//   按钮不是模型条目，点它发信号让主窗口打开模型管理弹窗）。
// - CompareViewer：中间的大画面，默认 A/B 擦除（Nuke 那种：单窗口，
//   左边 A 原片、右边 B 结果，中间一条竖线，拖竖线左右擦着对比）。
//   上面有模式切换：单窗口 / 双窗口 / A/B对比 / 擦除；
//   还有视图切换：原片 / 前景 / Alpha / 合成（点哪个，B 就显示哪个，
//   没跑出结果时 B 显示“还没有结果”而不是假图）。
//   双窗口是 Fusion 那种：左右两个 Viewer，1·A 原片、2·B 结果，同一帧同步。
//   粗选页打点用：setClickable(true) 后，左键前景点、右键背景点，
//   和原来 PreviewLabel 的用法一样（setPreviewPixmap / setPoints /
//   pointClicked 信号都保留，粗选页不用改打点逻辑）。
// - TimelineBar：底部细时间轴：播放/暂停 + 滑杆 + 帧号（如 000123 / 1800）
//   + 一排帧缩略图。拖滑杆切帧时发 frameChanged，页面按帧号换预览图。
QGroupBox *makeParamCard(const QString &title, QWidget *parent,
                         QVBoxLayout **contentOut);
int fillInstalledModels(QComboBox *combo, const QJsonArray &models,
                        const QString &module, const QString &savedId);
QWidget *makeModelHint(QWidget *parent, ActionButton **buttonOut);

// 滑杆参数行：中文标签左、QSlider 中间撑满、数值右对齐（参考图样式：
// 蓝色轨道 + 圆形手柄）。format 为空时数值显示为“数字 + 单位”
// （如 10px、3帧）；传了 format 就按它显示（如平滑强度 0-100 存成 0.55）。
// valueOut 不为空时回填数值标签（调用方想一起置灰它时用）。
QHBoxLayout *makeSliderRow(const QString &label, int min, int max, int step,
                           int value, const QString &unit, const QString &tooltip,
                           QSlider **out, QLabel **valueOut = nullptr,
                           const std::function<QString(int)> &format = {});

// 开关（44x24 药丸，开蓝关灰）已拆到 mattebox_page_switch.h/.cpp；
// 缩略图条已拆到 mattebox_page_thumb_strip.h/.cpp。
// 这里只留声明，TimelineBar / 抠像页拿指针用。
class Switch;
class ThumbStrip;

class CompareViewer final : public QWidget {
    Q_OBJECT
public:
    // 0 单窗口：只看 B（没结果时看 A）；1 双窗口：左右两个 Viewer；
    // 2 A/B对比：单窗口擦除，竖线在中间；3 擦除：单窗口擦除，
    // 鼠标在图上按住拖动也能推竖线（A/B对比只拖竖线手柄）。
    enum Mode { Single = 0, Dual = 1, WipeCompare = 2, WipeErase = 3 };
    explicit CompareViewer(QWidget *parent = nullptr);
    void setSourceImage(const QPixmap &pix);  // A：原片
    void setResultImage(const QPixmap &pix, const QString &label);  // B：结果
    void setPreviewPixmap(const QPixmap &pix);  // 同 setSourceImage（粗选/导入页旧用法）
    void setImageSize(const QSize &size);       // 打点换算用的原图尺寸
    void setPoints(const QList<QPoint> &fg, const QList<QPoint> &bg);
    void setClickable(bool clickable);
    void setMode(int mode);
    int mode() const { return m_mode; }
    void setViewMode(int index);  // 0 原片 / 1 前景 / 2 Alpha / 3 合成
    int viewMode() const { return m_view; }
    void setFrameText(const QString &text);
    // 缩放：0 = 适应；否则 25 / 50 / 100 / 200。
    void setZoomPercent(int percent);
signals:
    void viewChanged(int index);
    void modeChanged(int mode);
    void pointClicked(const QPoint &pos, bool foreground);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void updateZoomLabel();
    class Canvas;
    Canvas *m_canvas = nullptr;
    SegmentedControl *m_modeSeg = nullptr;  // 模式切换条：页里代码切模式
                                            // （如粗选页设单窗口）时也要同步它
    QPushButton *m_zoomLabelButton = nullptr;
    int m_mode = WipeCompare;  // 默认就是 A/B 擦除（CC 2026-12-10 确认）
    int m_view = 0;
};

class TimelineBar final : public QWidget {
    Q_OBJECT
public:
    explicit TimelineBar(QWidget *parent = nullptr);
    // totalFrames：总帧数；frameDir：帧文件夹（有就取缩略图，没有就只显示帧号）。
    void setFrames(int totalFrames, const QString &frameDir, double fps);
    void setFrame(int frame);
    int frame() const { return m_frame; }
signals:
    void frameChanged(int frame);

private slots:
    void onPlayToggled();
    void onTick();
    void onStepFrame(int delta);
    void onJumpToStart();
    void onJumpToEnd();
    void onThumbSelected(int frame);

private:
    void updateLabels();
    void updatePlayButtons();
    QToolButton *makeTransportButton(const QString &text, const QString &tooltip,
                                     int minHeight = 0);

    QToolButton *m_playButton = nullptr;     // 第一行播放 / 暂停
    QToolButton *m_playButtonBig = nullptr;  // 第二行大播放按钮
    QLabel *m_frameLabel = nullptr;
    QLabel *m_fpsLabel = nullptr;
    QLabel *m_timecodeLabel = nullptr;
    QLabel *m_markerLabel = nullptr;  // 播放头帧号（如 142）
    ThumbStrip *m_strip = nullptr;
    QTimer *m_timer = nullptr;
    int m_frame = 0;
    int m_total = 0;
    double m_fps = 25.0;
    bool m_playing = false;
};

}  // namespace PageShared
