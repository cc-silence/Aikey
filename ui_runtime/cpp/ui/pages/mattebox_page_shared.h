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
class QLineEdit;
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

}  // namespace PageShared
