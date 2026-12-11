// MatteBox Phase 1：主窗口实现。骨架见 mattebox_main_window.h。

#include "mattebox_main_window.h"

#include "../controls/action_button.h"
#include "../controls/app_dialog.h"
#include "../controls/app_toast.h"
#include "../controls/color_palette_popup.h"
#include "../controls/navigation_splitter.h"
#include "../controls/side_navigation.h"
#include "../controls/title_menu_bar.h"
#include "../controls/title_status.h"
#include "../pages/files_page.h"
#include "../pages/mattebox_pages.h"
#include "../pages/mattebox_page_utils.h"
#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../theme/icons.h"
#include "../theme/theme.h"
#include "../theme/theme_appearance.h"
#include "../../runtime/runtime_paths.h"
#include "../../windowing/title_bar.h"
#include "child_window_host.h"
#include "mattebox_model_manager.h"
#include "mattebox_shortcuts.h"

#include <QAbstractButton>
#include <QAction>
#include <QShortcut>
#include <memory>
#include <QCloseEvent>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <QVBoxLayout>

// 第 27 轮补：拆模型管理时留下的孤括号——原来这里开着一个
// anonymous namespace 包 buildModelManagerBody，函数搬走后开括号
// 没了，闭括号留了下来，编不过。删掉。
MatteBoxMainWindow::MatteBoxMainWindow(MatteboxBridgeClient *bridge, QWidget *parent)
    : FramelessWindow(parent), m_bridge(bridge),
      m_project(MatteBoxProjectPtr::create()) {
    auto *shell = new QWidget;
    auto *pageLayout = new QHBoxLayout(shell);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(0);
    shell->setMinimumSize(0, 0);
    setWindowTitle(tr("MatteBox"));
    if (auto *caption = titleBar()->findChild<QLabel *>("captionTitle")) {
        caption->hide();
    }

    m_navigation = new SideNavigation(shell);
    m_navigation->setCollapsed(true);  // 导航：图标在上、中文名在下，约 104 像素宽
    m_navigation->hideSettingsButton();  // 模型管理不在左导航里，改从顶部菜单栏开

    setMinimumSize(1100, 620);
    setInitialSize(QSize(1560, 920));

    m_viewport = new QScrollArea(shell);
    m_viewport->setObjectName("pageViewport");
    m_viewport->setFrameShape(QFrame::NoFrame);
    m_viewport->setWidgetResizable(true);
    m_viewport->viewport()->setAutoFillBackground(false);

    auto *splitter = new NavigationSplitter(m_navigation, m_viewport, shell);
    m_splitter = splitter;
    auto *toggleNavigation = new QAction(this);
    toggleNavigation->setObjectName("toggleSideNavigation");
    titleBar()->addLeadingCommandButton(toggleNavigation);
    connect(toggleNavigation, &QAction::triggered, splitter,
            &NavigationSplitter::toggleNavigationVisible);
    const auto navigationState = [splitter, toggleNavigation] {
        const bool visible = splitter->navigationVisible();
        toggleNavigation->setIcon(Icons::glyph(visible ? "chevron-left"
                                                       : "chevron-right"));
        toggleNavigation->setToolTip(visible ? tr("隐藏侧栏") : tr("显示侧栏"));
    };
    connect(splitter, &NavigationSplitter::navigationVisibilityChanged, this,
            navigationState);
    connect(Theme::notifier(), &Theme::Notifier::scaleChanged, this,
            navigationState);
    navigationState();
    pageLayout->addWidget(splitter, 1);

    connect(m_navigation, &SideNavigation::pageRequested, this,
            &MatteBoxMainWindow::navigateToPage);
    connect(m_navigation, &SideNavigation::settingsRequested, this,
            &MatteBoxMainWindow::onSettingsRequested);
    connect(m_bridge, &MatteboxBridgeClient::bridgeError, this,
            &MatteBoxMainWindow::onBridgeError);
    connect(m_bridge, &MatteboxBridgeClient::bridgeEvent, this,
            &MatteBoxMainWindow::onBridgeEvent);
    // 任务进行中锁住左导航（CC 2026-12-10 决定：任务跑着不允许切页）。
    // 桥的 taskRunningChanged 是唯一的锁状态来源：回包/超时/桥退出/
    // stop() / 停止超时都会解开，不会永久卡死。停止按钮是用户自己
    // 解锁的办法（同日 CC 又决定：加真实的“停止”按钮）。
    connect(m_bridge, &MatteboxBridgeClient::taskRunningChanged, this,
            &MatteBoxMainWindow::onTaskRunningChanged);

    // 缺模块时各页 tooltip 里写的理由：置灰的导航项要点开看得到
    // 缺什么、去哪下。理由先设好，listModules 回来再按装没装置灰。
    m_navigation->setPageUnavailableTip(
        SideNavigation::SelectPage,
        tr("粗选还没装：去模型管理下载 SAM2，装好回来就能用。"));
    m_navigation->setPageUnavailableTip(
        SideNavigation::MattePage,
        tr("抠像还没装：去模型管理下载 MatAnyone 2，装好回来就能用。"));
    m_navigation->setPageUnavailableTip(
        SideNavigation::RefinePage,
        tr("精修还没装：去模型管理下载 ViTMatte，装好回来就能用。"));

    // 启动时问桥一次哪些模块装了：缺 sam2 就置灰“粗选”页，
    // 缺 matanyone2 置灰“抠像”页，缺 vitmatte 置灰“精修”页。
    // 置灰不是藏起来（CC 2026-12-10 决定）：导航项一直可见，
    // 点不了，tooltip 写清缺什么、去哪下。
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            [this](int id, bool ok, const QJsonObject &payload) {
                if (id != m_modulesReqId) {
                    return;
                }
                m_modulesReqId = -1;
                if (!ok) {
                    AppToast::show(this, tr("读模块列表失败：%1，缺模块的页可能没置灰。")
                                       .arg(PageShared::displayText(
                                           payload.value(QStringLiteral("message")).toString())),
                                   AppToast::Level::Error);
                    return;
                }
                const QJsonArray modules = payload.value(QStringLiteral("modules")).toArray();
                QMap<QString, bool> installed;
                for (const QJsonValue &v : modules) {
                    const QJsonObject m = v.toObject();
                    installed[m.value(QStringLiteral("module")).toString()] =
                        m.value(QStringLiteral("installed")).toBool();
                }
                m_navigation->setPageAvailable(SideNavigation::SelectPage,
                                               installed.value(QStringLiteral("sam2"), false));
                m_navigation->setPageAvailable(SideNavigation::MattePage,
                                               installed.value(QStringLiteral("matanyone2"), false));
                m_navigation->setPageAvailable(SideNavigation::RefinePage,
                                               installed.value(QStringLiteral("vitmatte"), false));
                // 正在看的页刚变成缺模块（比如上次保存的页是粗选，
                // 这次 SAM2 文件夹没了）：别让用户留在置灰的页里，
                // 回到导入页。导入页不依赖任何模块，永远可用。
                // 任务跑着时不切页（导航锁着，showPage 也会拦）。
                if (!m_navLocked && m_page >= 0 &&
                    !m_navigation->pageAvailable(m_page)) {
                    showPage(SideNavigation::ImportPage);
                }
            });
    refreshModuleAvailability();
    // 模型下载完立刻刷新：左导航置灰状态 + 当前页模型下拉，
    // 不用重启、不用切页。别的页切过去时本来就会重建并重读。
    connect(m_bridge, &MatteboxBridgeClient::modelInstalledChanged, this,
            [this](const QString &modelId) {
                Q_UNUSED(modelId)
                refreshModuleAvailability();
                refreshCurrentPageModels();
            });

    setContent(shell);
    showPage(0);

    auto *appearance = ThemeAppearance::instance();
    auto *palette = new ColorPalettePopup(this);
    titleBar()->paletteButton->setVisible(appearance->colorButtonVisible());
    connect(appearance, &ThemeAppearance::colorButtonVisibilityChanged,
            titleBar()->paletteButton, &QWidget::setVisible);
    connect(titleBar()->paletteButton, &QAbstractButton::clicked, palette,
            [this, palette] { palette->toggleNear(titleBar()->paletteButton); });
    titleBar()->addStatusWidget(new TitleStatus(titleBar()));

    // 顶部菜单栏（CC 2026-12-10：留着，以后能用到；头像、问号、设置
    // 那些没用的图标不留）。模板规矩：菜单走 TitleMenuBar + AppMenu，
    // 不自己 new QMenuBar。没有对应功能的菜单项不造假按钮：
    // “编辑”现在确实没有编辑操作，就放一条禁用的说明，别点出空菜单。
    auto *menus = new TitleMenuBar(titleBar());
    titleBar()->addCommandWidget(menus);
    connect(menus, &TitleMenuBar::commandAdded, titleBar(),
            &TitleBar::commandWidgetAdded);
    const auto menuAction = [this](const char *id, const QString &label) {
        auto *item = new QAction(label, this);
        item->setObjectName(QString::fromLatin1(id));
        return item;
    };
    auto *goImport = menuAction("goImport", tr("导入视频"));
    auto *quitApp = menuAction("quitApp", tr("退出"));
    // 第 3 轮：编辑菜单里放“快捷键设置”（Fusion 9.0.2 默认键位表，
    // 点动作那行直接按新键改，改完切一次页生效）。
    auto *shortcutSettings = menuAction("shortcutSettings", tr("快捷键设置…"));
    auto *toggleNav = menuAction("toggleNavigation", tr("显示 / 隐藏左侧导航"));
    auto *openModels = menuAction("openModelManager", tr("打开模型管理"));
    auto *aboutApp = menuAction("aboutApp", tr("关于 MatteBox"));
    menus->addMenu("file", tr("文件"), {goImport, quitApp});
    menus->addMenu("edit", tr("编辑"), {shortcutSettings});
    menus->addMenu("view", tr("视图"), {toggleNav});
    menus->addMenu("help", tr("帮助"), {aboutApp});
    // “打开模型管理”只在下面“模型管理”菜单里出现一次：以前
    // “窗口”菜单里也放了一份，同一个动作两个入口，是重复项。
    menus->addMenu("models", tr("模型管理"), {openModels});
    connect(goImport, &QAction::triggered, this, [this] {
        navigateToPage(SideNavigation::ImportPage);
        if (auto *page = qobject_cast<ImportPage *>(m_viewport->widget())) {
            page->requestChooseVideo();
        }
    });
    connect(shortcutSettings, &QAction::triggered, this,
            &MatteBoxMainWindow::openShortcutSettingsWindow);
    connect(quitApp, &QAction::triggered, this, &QWidget::close);
    connect(toggleNav, &QAction::triggered, m_splitter,
            &NavigationSplitter::toggleNavigationVisible);
    connect(openModels, &QAction::triggered, this,
            &MatteBoxMainWindow::openModelManagerWindow);
    connect(aboutApp, &QAction::triggered, this, [this] {
        AppToast::show(this, tr("MatteBox：影视抠像，SAM2 粗选 → ViTMatte 精修 → "
                                "MatAnyone 2 时间抠像，导出给 Resolve / Nuke / AE。"),
                       AppToast::Level::Success);
    });
    // Fusion 快捷键（主窗口级）：F4 隐藏/显示面板（MatteBox 里是
    // 左侧导航）、F7 切到抠像页（时间轴在那）、F12 渲染（切到抠像页
    // + 点开始抠像）。键位按设置里的来。
    {
        // Ctrl+O 打开：全窗口只注册这一份，切到导入页直接弹选文件
        // （以前主窗口和导入页各注册一个同键，导入页上 ambiguous
        // 两边都不触发，别页只切页不弹框）。
        auto *open = new QShortcut(MatteboxShortcuts::sequence(
                                       QStringLiteral("open")), this);
        connect(open, &QShortcut::activated, this, [this] {
            navigateToPage(SideNavigation::ImportPage);
            if (auto *page = qobject_cast<ImportPage *>(m_viewport->widget())) {
                page->requestChooseVideo();
            }
        });
        auto *f4 = new QShortcut(MatteboxShortcuts::sequence(
                                     QStringLiteral("toggle_views")), this);
        connect(f4, &QShortcut::activated, m_splitter,
                &NavigationSplitter::toggleNavigationVisible);
        auto *f7 = new QShortcut(MatteboxShortcuts::sequence(
                                     QStringLiteral("timeline_view")), this);
        connect(f7, &QShortcut::activated, this, [this] {
            navigateToPage(SideNavigation::MattePage);
        });
        auto *f12 = new QShortcut(MatteboxShortcuts::sequence(
                                      QStringLiteral("render")), this);
        connect(f12, &QShortcut::activated, this, [this] {
            navigateToPage(SideNavigation::MattePage);
            if (auto *page = qobject_cast<MattePage *>(m_viewport->widget())) {
                page->requestStart();
            }
        });
    }
    connect(menus, &TitleMenuBar::windowMoveRequested, this,
            &FramelessWindow::beginTitleCommandMove);
    connect(menus, &TitleMenuBar::popupActiveChanged, titleBar(),
            &TitleBar::setAuxiliaryHold);
}

void MatteBoxMainWindow::onTaskRunningChanged(bool running) {
    // 任务进行中锁住左导航（CC 2026-12-10 决定）：锁住时 6 个页按钮 +
    // 左下角设置按钮全部禁用，tooltip 写“任务进行中，点“停止”停掉它
    // 再切页，或等它跑完”。解开时按缺模块状态恢复（缺模块的页还是置灰的）。
    // R19：以前提示只写“等它跑完”，没提停止按钮——用户不知道有
    // 停止按钮能主动解开，会干等最长 60 分钟。
    // 解锁的办法：任务跑完 / 失败 / 超时自动解开；用户点各页工具栏的
    // “停止”按钮主动停（同日 CC 决定加的真实停止按钮）；关窗口也会
    // 停桥（closeEvent）。见 docs/ARCHITECTURE.md 的停止协议。
    m_navLocked = running;
    if (m_navigation) {
        m_navigation->setNavigationLocked(running);
    }
    if (!running) {
        // 任务跑着时下完的模型，任务一结束再刷一次导航和下拉，
        // 保证状态是最新的（下载完当时其实也刷过，这里兜底）。
        refreshModuleAvailability();
        refreshCurrentPageModels();
    }
}

void MatteBoxMainWindow::refreshModuleAvailability() {
    if (m_modulesReqId != -1) {
        return;  // 已经在问了，别叠发。
    }
    m_modulesReqId =
        m_bridge->sendQueryRequest(QStringLiteral("listModules"), {});
}

void MatteBoxMainWindow::refreshCurrentPageModels() {
    QWidget *page = m_viewport ? m_viewport->widget() : nullptr;
    if (auto *select = qobject_cast<SelectPage *>(page)) {
        select->refreshModels();
    } else if (auto *matte = qobject_cast<MattePage *>(page)) {
        matte->refreshModels();
    } else if (auto *refine = qobject_cast<RefinePage *>(page)) {
        refine->refreshModels();
    }
}

void MatteBoxMainWindow::navigateToPage(int page) {
    if (page < 0 || page >= SideNavigation::PageCount) {
        return;
    }
    // 锁住时不允许切页：导航按钮本身已禁用，这里是第二道拦，
    // 防着快捷键/程序调用绕开按钮直接调进来。
    if (m_navLocked && page != m_page) {
        AppToast::show(this, tr("任务进行中：点“停止”停掉它再切页，或等它跑完。"),
                       AppToast::Level::Warning);
        return;
    }
    if (m_splitter) {
        m_splitter->setNavigationVisible(true);
    }
    showPage(page);
}

void MatteBoxMainWindow::showPage(int page) {
    if (page < 0 || page >= SideNavigation::PageCount) {
        return;
    }
    // 锁住时不允许切页：这里是唯一的切页入口（navigateToPage、
    // restoreNavigation、启动回包都走这里），只在这里拦一次就够了。
    // navigateToPage 里那道拦是给用户看提示的，这里是兜底——
    // 万一以后有别的调用方直接调 showPage，锁也不能被绕开。
    // 同一页重进不算切页（page == m_page 时下面直接 return）。
    if (m_navLocked && page != m_page) {
        AppToast::show(this, tr("任务进行中：点“停止”停掉它再切页，或等它跑完。"),
                       AppToast::Level::Warning);
        return;
    }
    // 缺模块的页是置灰的，进不去：保存的上次页面是粗选、这次 SAM2
    // 没装，就回导入页，别把置灰页的内容建出来。
    // 导入页不依赖任何模块，永远可用，不会递归到底。
    if (!m_navigation->pageAvailable(page)) {
        if (page != SideNavigation::ImportPage) {
            AppToast::show(this, tr("这个页面还没装：去模型管理下载对应的模型。"),
                           AppToast::Level::Warning);
            showPage(SideNavigation::ImportPage);
        }
        return;
    }
    if (page == m_page && m_viewport->widget()) {
        return;
    }
    releasePage();
    m_page = page;
    m_navigation->setCurrentPage(page);
    if (m_rememberPage) {
        auto settings = RuntimePaths::settings();
        settings.setValue("navigation/lastPage", SideNavigation::pageKey(page));
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            AppToast::show(this, tr("保存上次页面失败"), AppToast::Level::Error);
        }
    }
    QWidget *content = nullptr;
    switch (page) {
        case SideNavigation::ImportPage: {
            auto *importPage = new ImportPage(m_bridge, m_project, m_viewport);
            connect(importPage, &ImportPage::goSelectPageRequested, this,
                    [this] { navigateToPage(SideNavigation::SelectPage); });
            content = importPage;
            break;
        }
        case SideNavigation::SelectPage: {
            auto *selectPage = new SelectPage(m_bridge, m_project, m_viewport);
            connect(selectPage, &SelectPage::openModelManagerRequested, this,
                    &MatteBoxMainWindow::openModelManagerWindow);
            connect(selectPage, &SelectPage::importFileRequested, this,
                    &MatteBoxMainWindow::onImportFileRequested);
            content = selectPage;
            break;
        }
        case SideNavigation::MattePage: {
            auto *mattePage = new MattePage(m_bridge, m_project, m_viewport);
            connect(mattePage, &MattePage::openModelManagerRequested, this,
                    &MatteBoxMainWindow::openModelManagerWindow);
            connect(mattePage, &MattePage::importFileRequested, this,
                    &MatteBoxMainWindow::onImportFileRequested);
            content = mattePage;
            break;
        }
        case SideNavigation::RefinePage: {
            auto *refinePage = new RefinePage(m_bridge, m_project, m_viewport);
            connect(refinePage, &RefinePage::openModelManagerRequested, this,
                    &MatteBoxMainWindow::openModelManagerWindow);
            connect(refinePage, &RefinePage::importFileRequested, this,
                    &MatteBoxMainWindow::onImportFileRequested);
            content = refinePage;
            break;
        }
        case SideNavigation::ExportPage: {
            auto *exportPage = new ExportPage(m_bridge, m_project, m_viewport);
            connect(exportPage, &ExportPage::importFileRequested, this,
                    &MatteBoxMainWindow::onImportFileRequested);
            content = exportPage;
            break;
        }
        case SideNavigation::TemplateDemoPage: {
            // 模板原样文件浏览器：不改功能、不改样式，懒加载。
            // 只在外面包一层工具栏，放“导出日志”按钮（CC 2026-12-10 决定：
            // 每个窗口都要有导出日志按钮，位置要明显）。模板演示页没有
            // AI 任务，所以没有停止按钮；FilesPage 本身一个字都不改。
            // 包裹层不加说明文字行：说明文字占一行挤画面，按钮右对齐即可。
            auto *wrapper = new QWidget(m_viewport);
            auto *wrapLayout = new QVBoxLayout(wrapper);
            wrapLayout->setContentsMargins(0, 0, 0, 0);
            auto *barRow = new QHBoxLayout();
            barRow->addStretch();
            auto *exportButton = new ActionButton(
                new QAction(tr("导出日志"), wrapper), QString(), 0, wrapper);
            exportButton->setToolTip(
                tr("导出模板演示窗口的出错日志（只导错的，成功的日志不导）。\n"
                   "一条出错日志都没有时，会提示“这个窗口没有出错日志”，不会导出空文件。"));
            barRow->addWidget(exportButton);
            wrapLayout->addLayout(barRow);
            auto *files = new FilesPage(wrapper, nullptr, true,
                                        FilesPage::Presentation::Browser, nullptr, false);
            wrapLayout->addWidget(files, 1);
            connect(exportButton, &ActionButton::clicked, this,
                    [this, wrapper] {
                        const QString message = MatteBoxErrorLog::exportLog(
                            QStringLiteral("template"), wrapper);
                        if (message.isEmpty()) {
                            return;  // 用户在保存框里点了取消
                        }
                        // “没有出错日志”是提示不是成功，别用绿勾误导人。
                        const auto level =
                            message.startsWith(QStringLiteral("导出失败"))
                                ? AppToast::Level::Error
                                : message.startsWith(QStringLiteral("这个窗口没有"))
                                      ? AppToast::Level::Warning
                                      : AppToast::Level::Success;
                        AppToast::show(this, message, level);
                    });
            content = wrapper;
            break;
        }
        default:
            break;
    }
    if (content) {
        m_viewport->setWidget(content);
    }
}

void MatteBoxMainWindow::releasePage() {
    if (!m_viewport->widget()) {
        return;
    }
    // 模板规矩：切换页先销毁旧页内容，不缓存隐藏的窗口树。
    delete m_viewport->takeWidget();
}

void MatteBoxMainWindow::restoreNavigation() {
    if (auto *splitter = findChild<NavigationSplitter *>()) {
        splitter->enablePreferences();
    }
    const int page = SideNavigation::pageFromKey(
        RuntimePaths::settings().value("navigation/lastPage", "import").toString());
    m_rememberPage = true;
    showPage(page);
}

void MatteBoxMainWindow::onSettingsRequested() {
    openModelManagerWindow();
}

void MatteBoxMainWindow::openModelManagerWindow() {
    // 模板规矩：独立窗口走 ChildWindowHost + layout factory，不另造窗口壳；
    // 激活复用已开窗口，关闭销毁内容。
    // 弹窗要够宽：里面 3 张卡并排，每张最少 340 像素，加间距和边距
    // 要约 1100 宽；17 行模型竖着放不下时卡片区自己纵向滚动。
    // 高 900：1080 的屏放得下，三张卡所有行打开第一眼就完整看得见，
    // 不靠滚下去才看得全、最后一行不切半行（CC 2026-12-11 两次指出）。
    // restoreAtLeastPreferred=true：以前存过的矮几何也按 900 取大。
    ChildWindowHost::forOwner(this)->open(
        "model-manager", tr("模型管理"),
        [this] { return buildModelManagerBody(m_bridge, this); },
        QSize(1290, 900), QSize(1000, 480), true);
}

void MatteBoxMainWindow::openShortcutSettingsWindow() {
    // 模板规矩：独立窗口走 ChildWindowHost + layout factory，不另造窗口壳；
    // 激活复用已开窗口，关闭销毁内容。
    ChildWindowHost::forOwner(this)->open(
        "shortcuts", tr("快捷键设置"),
        [this] { return MatteboxShortcuts::buildSettingsBody(this); },
        QSize(880, 780), QSize(640, 460));
}

void MatteBoxMainWindow::onImportFileRequested(const QStringList &paths) {
    // 别的页的大画面上拖进来的文件：在线网址导不了（没有本地文件），
    // 先明说；本地文件收进工程、切到导入页，由导入页接手导。
    QStringList localPaths;
    for (const QString &path : paths) {
        if (!path.startsWith(QStringLiteral("http://")) &&
            !path.startsWith(QStringLiteral("https://"))) {
            localPaths.append(path);
        }
    }
    if (localPaths.isEmpty()) {
        AppToast::show(this, tr("浏览器里的在线视频要先下载到本地再拖进来，"
                                "直接拖网址导不了。"),
                       AppToast::Level::Warning);
        return;
    }
    m_project->pendingDropPaths = localPaths;
    navigateToPage(SideNavigation::ImportPage);
}

void MatteBoxMainWindow::showSavedState() {
    FramelessWindow::showSavedState();
    // 主窗口铺满屏：参考图是全屏深色界面，旧的 70% 宽小浮窗
    // 在黑底上只占中间一块。已最大化就不再调一次。
    if (!isMaximized()) {
        showMaximized();
    }
    // 没窗口管理器的环境（Xvfb）里 setWindowState 只改标志位，
    // 没人把窗口真正放大：直接按工作区几何摆满。Windows 下 DWM
    // 已经把最大化窗口摆满了，这里是同一个矩形，不会动。
    if (auto *screen = this->screen()) {
        const QRect available = screen->availableGeometry();
        if (geometry() != available) {
            setGeometry(available);
            // setGeometry 会把最大化标志清掉：再调一次最大化，
            // 让模板按最大化算阴影边距（0），内容真正贴满工作区，
            // 不留 38px 黑边。只改标志位，不再动几何。
            showMaximized();
        }
    }
}

void MatteBoxMainWindow::closeEvent(QCloseEvent *event) {
    if (m_closeConfirmed) {
        if (m_bridge) {
            m_bridge->stop();
        }
        FramelessWindow::closeEvent(event);
        return;
    }
    // 关主窗口先确认（CC 要求）：没任务也要确认；有任务/下载时
    // 写清正在跑什么、关了会停。取消则窗口保留，什么都不停。
    event->ignore();
    if (m_closeDialogOpen) {
        return;
    }
    const QString task = m_bridge ? m_bridge->currentTaskDescription()
                                  : QString();
    const QStringList downloads =
        m_bridge ? m_bridge->activeDownloadDescriptions() : QStringList();
    QString message;
    if (task.isEmpty() && downloads.isEmpty()) {
        message = tr("确定要关闭 MatteBox 吗？");
    } else {
        QStringList lines;
        if (!task.isEmpty()) {
            lines.append(tr("正在跑的任务：%1").arg(task));
        }
        for (const QString &download : downloads) {
            lines.append(tr("正在下载的模型：%1").arg(download));
        }
        message = lines.join(QStringLiteral("\n")) +
                  tr("\n\n关了会停掉上面的任务和下载。已下载的部分会保留，"
                     "下次能断点续传；任务的半成品不完整，别当正式结果用。");
    }
    m_closeDialogOpen = true;
    auto *dialog = AppDialog::choice(
        this, tr("关闭 MatteBox"), message, tr("关闭"),
        [this] {
            m_closeConfirmed = true;
            close();
        },
        tr("取消"), [] {});
    if (!dialog) {
        m_closeDialogOpen = false;
        return;
    }
    // 点外面/按 Esc 关掉弹窗不走回调：靠 destroyed 复位，
    // 不然下次关窗弹窗再也出不来。
    connect(dialog, &QObject::destroyed, this,
            [this] { m_closeDialogOpen = false; });
}

void MatteBoxMainWindow::onBridgeError(const QString &message) {
    // 桥级别的错（启动失败、退出、请求被拒）按当前正在看的页记日志：
    // 页面自己的请求失败已经在各页里记过了，这里只记桥自己报的错，
    // 不重复。m_page 是 SideNavigation 的页号，pageKey 和日志窗口
    // 键名是一一对应的（import/select/matte/refine/export/template）。
    if (m_page >= 0) {
        MatteBoxErrorLog::record(SideNavigation::pageKey(m_page),
                                 tr("桥"), QStringLiteral("BRIDGE_ERROR"),
                                 message);
    }
    AppToast::show(this, message, AppToast::Level::Error);
}

void MatteBoxMainWindow::onBridgeEvent(const QString &name, const QJsonObject &data) {
    Q_UNUSED(name)
    Q_UNUSED(data)
    // 模型管理窗口自己连 bridgeEvent 更新进度条；主窗口这里不额外处理。
}
