// 页面骨架：每个抠像页的同一套外框（CC 2026-12-10：v5 样子统一）。
//
// 五个页原来各写了一份一模一样的骨架：QScrollArea（280px 宽、
// 横向滚动关掉）+ 中间区域 + mainLayout（边距 8、间距 8）+
// centre（拉伸 3）+ 右侧滚动区。抽到这里只留一份，各页只传
// 自己的内容（查看器、时间轴、参数卡片），不再各写骨架。
//
// 注意：左边瘦图标导航是主窗口的，不在页面里；这里只管页面内部。

#pragma once

#include <QWidget>

class QLayout;
class QScrollArea;
class QVBoxLayout;

namespace PageShared {

// 页面骨架：返回中间区域（centre，页里往里面放查看器 + 时间轴）和
// 右侧滚动区里的内容布局（rightContent，页里往里面放参数卡片）。
// rightScroll 本身由骨架建好挂在外层布局里；页里不用管它。
struct PageShell {
    QWidget *centre = nullptr;         // 中间区域：查看器 + 时间轴
    QVBoxLayout *rightContent = nullptr;  // 右侧 280px 参数区的内容布局
    QScrollArea *rightScroll = nullptr;   // 右侧滚动区（骨架持有）
};

// 在 page 自己的外层布局（mainLayout，边距 8、间距 8）上建骨架：
// 中间区域占拉伸 3，右侧滚动区固定 280px。
// page 是页面 widget 本身；调用后 page 的布局就是 mainLayout。
PageShell makePageShell(QWidget *page);

// 右侧参数区宽度：模板 dp 换算过的 280px，各页统一，不许各写各的数。
int rightPanelWidthDp();
}  // namespace PageShared
