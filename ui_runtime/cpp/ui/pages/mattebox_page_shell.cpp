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
    rightLayout->setContentsMargins(0, 0, 0, 0);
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
