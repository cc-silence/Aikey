// 竖工具栏：查看器右侧、参数面板左侧的那条窄竖条（CC 2026-12-10
// 按参考图确认）。公用共享组件，只写这一份；各窗口只传自己的工具列表。
//
// 外观和行为全在这里统一：窄竖条、图标 24dp、间距 8dp、选中态蓝色高亮、
// 悬停、tooltip、禁用置灰。工具不同，但组件是同一个；以后加新工具、
// 改样式只改这里，各窗口一起生效。
//
// 按钮是模板 ActionButton（图标模式 + QActionGroup 互斥），图标是模板
// Icons::paint 画的矢量字形（brush/trimap/eraser/lasso/marquee/
// eyedropper/hand/zoom/heal/frames），不自己写 QSS、不手画图标。
// 本组件不含抠像业务逻辑：点选只发信号，画笔怎么画、取色怎么取，
// 由各页自己接；没接通的工具请传 enabled=false + tooltip 写明原因。

#pragma once

#include <QActionGroup>
#include <QWidget>

class ActionButton;
class QVBoxLayout;

// 竖工具栏里的一项。id 是唯一键（各页按 id 认工具）；iconName 是模板
// 图标名（见 Icons::names()）；shortcutText 只显示在 tooltip 里，
// 快捷键本身由各页按 MatteboxShortcuts 登记表接，不在这里硬编码。
struct MatteBoxToolItem {
    QString id;
    QString iconName;
    QString label;
    QString tooltip;
    QString shortcutText;
    bool enabled = true;
    // 互斥切换的工具（画笔/橡皮/套索……）= true；一次性动作
    // （导入视频/打开文件夹……）= false，点了不保持选中。
    bool checkable = true;
};

class MatteBoxToolBar final : public QWidget {
    Q_OBJECT
public:
    explicit MatteBoxToolBar(QWidget *parent = nullptr);

    // 按列表渲染整条工具栏；空列表 = 这页不需要工具栏，整条隐藏。
    void setTools(const QList<MatteBoxToolItem> &tools);
    // 选中某项（只对 checkable 的项有效）；空串 = 全部不选。
    void setCurrentTool(const QString &id);
    QString currentTool() const { return m_currentId; }
    void setToolEnabled(const QString &id, bool enabled);

signals:
    // 点了工具（一次性动作和切换都发）；切换类工具还会再发 currentToolChanged。
    void toolActivated(const QString &id);
    void currentToolChanged(const QString &id);

private:
    void syncSelection();

    QVBoxLayout *m_layout = nullptr;
    QActionGroup *m_group = nullptr;
    QList<QAction *> m_actions;
    QList<ActionButton *> m_buttons;
    QString m_currentId;
};
