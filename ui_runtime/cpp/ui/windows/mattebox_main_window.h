// MatteBox Phase 1：主窗口。骨架见 Win_box 的 WinboxMainWindow，
// 左导航改成 MatteBox 的 6 页：导入 / 粗选 / 抠像 / 精修 / 导出 / 模板演示。
//
// - 第 6 页“模板演示”是模板原样的文件浏览器（FilesPage），不改功能、不改样式，
//   点开就是原来的演示页；平时懒加载，不占内存。
// - 左下角设置按钮打开模型管理 + 设置窗口（ChildWindowHost + layout factory，
//   模板规矩：不另造窗口壳；激活复用已开窗口，关闭销毁内容）。
// - 桥由主窗口持有（唯一的桥 owner），退出时先停桥再关窗口。

#pragma once

#include "../pages/mattebox_pages.h"
#include "../../windowing/frameless_window.h"

class MatteboxBridgeClient;
class SideNavigation;
class NavigationSplitter;
class QScrollArea;
class QCloseEvent;

class MatteBoxMainWindow final : public FramelessWindow {
    Q_OBJECT
public:
    explicit MatteBoxMainWindow(MatteboxBridgeClient *bridge, QWidget *parent = nullptr);

    void restoreNavigation();
    // 第 27 轮 Linux 首跑：基类 FramelessWindow::showSavedState 不是
    // virtual，这里不能标 override（标了编不过）。实现只是调基类的，
    // 隐藏不影响行为。
    void showSavedState();

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void navigateToPage(int page);
    void onSettingsRequested();
    void onBridgeError(const QString &message);
    void onBridgeEvent(const QString &name, const QJsonObject &data);
    // 长任务开始/结束：锁住/解开左导航（CC 2026-12-10 决定）。
    void onTaskRunningChanged(bool running);

private:
    void showPage(int page);
    // 问桥哪些模块装了，按结果置灰/解灰左导航。启动时、模型下载
    // 完、长任务结束时都调它（并发短查询，任务跑着也能问）。
    void refreshModuleAvailability();
    // 当前页的模型下拉立刻刷新（下载完不用切页/重启）。
    void refreshCurrentPageModels();
    void releasePage();
    void openModelManagerWindow();
    void openShortcutSettingsWindow();
    void onImportFileRequested(const QStringList &paths);

    MatteboxBridgeClient *m_bridge = nullptr;
    MatteBoxProjectPtr m_project;
    SideNavigation *m_navigation = nullptr;
    NavigationSplitter *m_splitter = nullptr;
    QScrollArea *m_viewport = nullptr;
    int m_page = -1;
    bool m_rememberPage = false;
    // 任务进行中左导航锁住（onTaskRunningChanged 设）：navigateToPage
    // 在这里再拦一道，防着快捷键/程序调用绕开导航按钮直接切页。
    bool m_navLocked = false;
    // 关窗口确认：用户在弹窗里点了“关闭”才置 true，closeEvent
    // 第二次进来才真关（停桥）。弹窗开着时重复关窗不叠弹窗。
    bool m_closeConfirmed = false;
    bool m_closeDialogOpen = false;
    int m_modulesReqId = -1;  // refreshModuleAvailability 的查询 id
};
