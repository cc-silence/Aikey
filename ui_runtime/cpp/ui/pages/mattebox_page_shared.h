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
#include "../controls/action_button.h"  // 第 4 轮：TimelineBar::makeTransportButton 的默认参数要用 ActionButton::Appearance 的完整定义，光前置声明不够。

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
class QResizeEvent;
class ActionButton;
class SegmentedControl;
class OptionSelect;
class NumberInput;
class ScaleSlider;
class CheckBox;
class TextInput;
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
    // 第 3 轮：别的页的大画面上拖进来的文件（主窗口先收下、切到导入页
    // 再导）：导入页建好时取走这份、清空，别留着下次重进又导一遍。
    QStringList pendingDropPaths;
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
//   第 4 轮收紧：卡内边距和行距按参考图密度收小（之前太松）。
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
// - TimelineBar：Fusion 风格时间轴：上行刻度尺（帧号 + 播放头 +
//   入/出范围，可点、可拖），下行左只有入点/出点（第 4 轮：帧号 /
//   帧率 / 时间码 / 蓝色帧号 pill 全删了），下行右是运输按钮
//   （只有一套）+ 绿色主按钮。拖刻度尺切帧时发 frameChanged，
//   页面按帧号换预览图；改范围发 rangeChanged。
QGroupBox *makeParamCard(const QString &title, QWidget *parent,
                         QVBoxLayout **contentOut);
int fillInstalledModels(OptionSelect *combo, const QJsonArray &models,
                        const QString &module, const QString &savedId);
QWidget *makeModelHint(QWidget *parent, ActionButton **buttonOut);

// 滑杆参数行（第 3 轮：两段式——上行标签+数值、中间细滑条通栏、
// 下行最小/最大值小字；返回 QLayout*，调用方只管 addLayout）。
// format 为空时数值显示为“数字 + 单位”（如 10px、3帧）；
// 传了 format 就按它显示（如平滑强度 0-100 存成 0.55）。
// valueOut 不为空时回填数值标签（调用方想一起置灰它时用）。
// 第 4 轮：滑条是模板 ScaleSlider（Purpose::Palette：细滑条、无刻度数字），
// 不是原生 QSlider；页面传进来的滑条指针类型也跟着改成 ScaleSlider*。
QLayout *makeSliderRow(const QString &label, int min, int max, int step,
                       int value, const QString &unit, const QString &tooltip,
                       ScaleSlider **out, QLabel **valueOut = nullptr,
                       const std::function<QString(int)> &format = {});

// 开关（44x24 药丸，开蓝关灰）已拆到 mattebox_page_switch.h/.cpp。
// 缩略图条已删（第 3 轮：CC 说缩略图没用，时间轴不再画缩略图）。
class Switch;

class CompareViewer final : public QWidget {
    Q_OBJECT
public:
    // 0 单窗口：只看 B（没结果时看 A）；1 双窗口：左右两个 Viewer；
    // 2 A/B对比：单窗口擦除，竖线在中间；3 擦除：单窗口擦除，
    // 鼠标在图上按住拖动也能推竖线（A/B对比只拖竖线手柄）。
    enum Mode { Single = 0, Dual = 1, WipeCompare = 2, WipeErase = 3 };
    // 通道显示（Fusion R/G/B/A/C）：0 全彩，1 只看红，2 只看绿，
    // 3 只看蓝，4 只看 Alpha（灰度）。只改显示，不改数据。
    enum Channel { ChannelFull = 0, ChannelRed, ChannelGreen, ChannelBlue,
                   ChannelAlpha };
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
    // 预览切换条（顶栏中间，原片/前景/Alpha/合成）：默认隐藏，
    // 只有抠像页开它；右边的“预览”卡已经拿掉了，预览只在这一处。
    void setPreviewSwitchVisible(bool visible);
    void setChannel(int channel);  // 见 Channel；改完重画，不改原图
    int channel() const { return m_channel; }
    // 导出日志按钮（顶栏最右，缩放组后面）：默认隐藏，只有抠像页开它；
    // 别的页导出日志还在各自工具栏里。点它发 exportLogClicked。
    void setExportLogVisible(bool visible);
    void setFrameText(const QString &text);
    // 缩放：0 = 适应；否则 25 / 50 / 100 / 200。
    void setZoomPercent(int percent);
    int zoomPercent() const;  // 当前档位（0 = 适应）
    int effectiveZoomPercent() const;  // 适应时按实际比例算出的百分比
signals:
    void viewChanged(int index);
    void modeChanged(int mode);
    void pointClicked(const QPoint &pos, bool foreground);
    void exportLogClicked();
    // 视频/图片序列拖到大画面上：文件路径列表（本地文件）。
    // 主窗口接住：不在导入页就先切到导入页，再由导入页导入。
    void fileDropped(const QStringList &paths);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void updateZoomLabel();
    // 通道过滤：只改显示用的那份图，原图存在 m_sourceOrig / m_resultOrig。
    QPixmap applyChannel(const QPixmap &pix) const;
    class Canvas;
    Canvas *m_canvas = nullptr;
    SegmentedControl *m_modeSeg = nullptr;  // 模式切换条：页里代码切模式
                                            // （如粗选页设单窗口）时也要同步它
    SegmentedControl *m_viewSeg = nullptr;  // 预览切换条（顶栏中间）
    // 第 4 轮：缩放组 / 导出日志是模板 ActionButton（QAction 驱动），
    // 不再是手写 QSS 的 QPushButton。文字变化走 QAction::setText。
    ActionButton *m_zoomLabelButton = nullptr;
    QAction *m_zoomLabelAction = nullptr;
    ActionButton *m_exportLogButton = nullptr;  // 顶栏“导出日志”
    QPixmap m_sourceOrig;
    QPixmap m_resultOrig;
    QString m_resultLabel;
    int m_channel = ChannelFull;
    int m_mode = WipeCompare;  // 默认就是 A/B 擦除（CC 2026-12-10 确认）
    int m_view = 0;
};

class TimelineBar final : public QWidget {
    Q_OBJECT
public:
    // 时间轴主按钮的状态（CC 2026-12-10 第 3 轮：开始按钮搬到时间轴行
    // 最右边）：Hidden 全藏（别的页）；Idle 绿色“▶ 开始抠像”；
    // Running “❚❚ 暂停”+“✕ 取消”；Paused “▶ 继续”+“✕ 取消”。
    enum PrimaryState { PrimaryHidden = 0, PrimaryIdle, PrimaryRunning,
                        PrimaryPaused };
    explicit TimelineBar(QWidget *parent = nullptr);
    // totalFrames：总帧数；frameDir：帧文件夹（有就取缩略图，没有就只显示帧号）。
    void setFrames(int totalFrames, const QString &frameDir, double fps);
    void setFrame(int frame);
    int frame() const { return m_frame; }
    // 渲染范围（in/out）：默认整段；播放在范围内循环（开了循环时），
    // 跳到开头/结尾跳的是范围两端；抠像/预览用这个范围。
    void setRange(int inFrame, int outFrame);
    int inFrame() const { return m_in; }
    int outFrame() const { return m_out; }
    int totalFrames() const { return m_total; }
    double fps() const { return m_fps; }
    bool isPlaying() const { return m_playing; }
    int direction() const { return m_direction; }
    bool loop() const;
    void setLoop(bool on);
    // 主按钮：别的页默认全藏；抠像页开 Idle，跑起来切 Running/Paused。
    void setPrimaryState(PrimaryState state);
    PrimaryState primaryState() const { return m_primaryState; }
    void setPrimaryEnabled(bool enabled);
public slots:
    // 快捷键入口（Fusion 9.0.2）：播放/暂停、倒放/正放、停播、逐帧、
    // 跳 10 帧、到范围两端。页里建 QShortcut 直接连这些槽。
    void playPause();
    void playForward();
    void playReverse();
    void stopPlayback();
    void stepFrame(int delta);
    void jumpFrames(int delta);
    void jumpToRangeStart();
    void jumpToRangeEnd();
signals:
    void frameChanged(int frame);
    void rangeChanged(int inFrame, int outFrame);
    void primaryStartClicked();
    void primaryPauseClicked();
    void primaryResumeClicked();
    void primaryCancelClicked();

private slots:
    void onPlayToggled();
    void onTick();
    void onStepFrame(int delta);
    void onJumpToStart();
    void onJumpToEnd();
    void onLoopToggled(bool on);
    void onRulerSeek(int frame);
    void onRulerRangeChanged(int inFrame, int outFrame);

private:
    void updateLabels();
    void updatePlayButtons();
    void updatePrimaryButtons();
    // 第 4 轮：运输按钮 / 主按钮是模板 ActionButton（QAction 驱动），
    // 入/出点是模板 NumberInput；下行左不再有帧号 / 帧率 / 时间码 /
    // 蓝色帧号 pill（CC：第 4 轮全删掉），只留入点 / 出点。
    // 主按钮颜色走模板：开始 / 继续是 ActionButton::Success（绿），
    // 暂停是 Primary（蓝），取消是 Danger（红）。
    ActionButton *makeTransportButton(QAction *action,
                                      ActionButton::Appearance appearance =
                                          ActionButton::Appearance::Plain);
    void setPlaying(bool playing, int direction);

    ActionButton *m_playButton = nullptr;  // 运输区播放 / 暂停（蓝底）
    QAction *m_playAction = nullptr;
    ActionButton *m_loopButton = nullptr;  // 循环开关
    QAction *m_loopAction = nullptr;
    QWidget *m_ruler = nullptr;       // 刻度尺：帧号 + 播放头 + 入/出范围
    NumberInput *m_inSpin = nullptr;  // 范围起点（入点）
    NumberInput *m_outSpin = nullptr;  // 范围终点（出点）
    ActionButton *m_primaryStart = nullptr;   // 绿色“▶ 开始抠像”
    QAction *m_primaryStartAction = nullptr;
    ActionButton *m_primaryPause = nullptr;   // “❚❚ 暂停”
    ActionButton *m_primaryResume = nullptr;  // “▶ 继续”
    ActionButton *m_primaryCancel = nullptr;  // “✕ 取消”
    PrimaryState m_primaryState = PrimaryHidden;
    QTimer *m_timer = nullptr;
    int m_frame = 0;
    int m_total = 0;
    int m_in = 0;
    int m_out = 0;
    double m_fps = 25.0;
    bool m_playing = false;
    int m_direction = 1;  // 1 正放，-1 倒放
};

}  // namespace PageShared
