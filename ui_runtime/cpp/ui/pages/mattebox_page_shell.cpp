// 页面骨架实现。见 mattebox_page_shell.h。

#include "mattebox_page_shell.h"

#include "../theme/theme.h"
#include <QHBoxLayout>
#include <QScrollArea>
#include <QVBoxLayout>

namespace PageShared {

int rightPanelWidthDp() {
    return Theme::dp(280);
}

PageShell makePageShell(QWidget *page) {
    auto *mainLayout = new QHBoxLayout(page);
    mainLayout->setContentsMargins(8, 8, 8, 8);
    mainLayout->setSpacing(8);
    auto *centre = new QWidget(page);
    centre->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    mainLayout->addWidget(centre, 3);
    auto *rightScroll = new QScrollArea(page);
    rightScroll->setWidgetResizable(true);
    rightScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    rightScroll->setFrameShape(QFrame::NoFrame);
    rightScroll->setFixedWidth(rightPanelWidthDp());
    auto *rightContent = new QWidget(rightScroll);
    auto *rightLayout = new QVBoxLayout(rightContent);
    // 右边距 = 模板滑条触发带宽（Theme::scrollTriggerWidth()，16dp）：
    // 模板滑条是悬浮覆盖式（PM_ScrollView_ScrollBarOverlap），不占自己
    // 的宽度，出现时浮在内容上面；以前内容贴到最右边，滑条一出现就
    // 盖住参数值最右边几个像素（10px、48帧 这类值被挡一半）。
    // 这里留出整条触发带，滑条只盖空隙，不盖字。滑条不出现时右边
    // 多 16dp 空隙，比被挡字好。不要改模板 ScrollStyle 的全局行为。
    rightLayout->setContentsMargins(0, 0, Theme::scrollTriggerWidth(), 0);
    rightLayout->setSpacing(8);
    rightScroll->setWidget(rightContent);
    mainLayout->addWidget(rightScroll);
    PageShell shell;
    shell.centre = centre;
    shell.rightContent = rightLayout;
    shell.rightScroll = rightScroll;
    return shell;
}

}  // namespace PageShared
