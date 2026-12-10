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
class ActionButton;
class MarkdownView;
class QAction;
class QMouseEvent;

// 薄 umbrella：5 个页各有自己的头文件（mattebox_page_*.h），
// 这里只负责一次性 include，旧代码 #include "mattebox_pages.h" 不用改。
// 共享件已按职责拆成单独文件（见 docs/ARCHITECTURE.md 文件分工表）：
// mattebox_project.h / mattebox_page_utils.h / mattebox_param_card.h /
// mattebox_model_select.h / mattebox_compare_viewer.h /
// mattebox_timeline_bar.h / mattebox_tool_bar.h / mattebox_page_shell.h。
#include "mattebox_page_import.h"
#include "mattebox_page_select.h"
#include "mattebox_page_matte.h"
#include "mattebox_page_refine.h"
#include "mattebox_page_export.h"
