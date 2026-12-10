#pragma once

// 跨页共享的工程状态：主窗口持有，5 个页共用一个指针。
// 视频、mask、前景/alpha 序列的路径都在这里，页之间不互相传参。
// 从 mattebox_page_shared.h 里拆出来单独成文件（CC 2026-12-10：
// 一个公用组件一个文件，不混在页面文件里）。

#include <QString>
#include <QStringList>
#include <QSharedPointer>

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
    int rangeIn = 0;     // 处理范围起点（截取段里的帧号，从 0 数）：
                         // 时间轴入点，各页共用；导入页的时间轴改它，
                         // 抠像/导出页按它跑。默认 0 = 段头。
    int rangeOut = -1;   // 处理范围终点（截取段里的帧号）；-1 = 段尾。
    // 第 3 轮：别的页的大画面上拖进来的文件（主窗口先收下、切到导入页
    // 再导）：导入页建好时取走这份、清空，别留着下次重进又导一遍。
    QStringList pendingDropPaths;
};
using MatteBoxProjectPtr = QSharedPointer<MatteBoxProject>;
