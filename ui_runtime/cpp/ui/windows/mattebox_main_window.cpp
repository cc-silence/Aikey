// MatteBox Phase 1：主窗口实现。骨架见 mattebox_main_window.h。

#include "mattebox_main_window.h"

#include "../controls/app_toast.h"
#include "../controls/color_palette_popup.h"
#include "../controls/navigation_splitter.h"
#include "../controls/side_navigation.h"
#include "../controls/title_status.h"
#include "../pages/files_page.h"
#include "../pages/mattebox_pages.h"
#include "../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../theme/icons.h"
#include "../theme/theme.h"
#include "../theme/theme_appearance.h"
#include "../../runtime/runtime_paths.h"
#include "../../windowing/title_bar.h"
#include "child_window_host.h"

#include <QAction>
#include <memory>
#include <QCloseEvent>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressBar>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>

namespace {

// 模型管理窗口的内容（ChildWindowHost 的 layout factory 造出来的 body）。
// 每行一个模型：名字 + 备注 + 状态 + 下载按钮 + 进度条。
// 下载按钮点一下就调桥的 downloadModel；进度走桥事件 downloadProgress。
QWidget *buildModelManagerBody(MatteboxBridgeClient *bridge, QWidget *host) {
    auto *body = new QWidget;
    auto *layout = new QVBoxLayout(body);
    layout->setContentsMargins(Theme::dp(16), Theme::dp(16), Theme::dp(16), Theme::dp(16));
    auto *title = new QLabel(
        QStringLiteral("模型管理\n\n每个模型一行：名字、大小、备注、装没装。点“下载”就下，"
                       "可以同时下多个，进度条显示速度和百分比。\n"
                       "先走国外直链（GitHub / Hugging Face 官方），不通自动换国内镜像。\n"
                       "下完放在 models/<模块>/ 里；SAM3 要先在 Hugging Face 申请权限并登录。"));
    title->setWordWrap(true);
    layout->addWidget(title);
    auto *list = new QListWidget(body);
    list->setObjectName(QStringLiteral("modelManagerList"));
    layout->addWidget(list, 1);
    auto *status = new QLabel(QStringLiteral("正在读模型列表…"), body);
    layout->addWidget(status);

    // 下载进度条按模型 id 存一份，桥事件来了更新对应的那条。
    // shared_ptr：窗口关了、连接断了就一起释放，不留泄漏。
    auto bars = std::make_shared<QMap<QString, QProgressBar *>>();
    // B9：状态 label 也按 id 存一份——下载完成要把“未安装”改成
    // “已安装”，以前只推 bar 到 100%，状态永远停在“未安装”。
    auto states = std::make_shared<QMap<QString, QLabel *>>();
    auto installedMap = std::make_shared<QMap<QString, bool>>();
    auto reqId = std::make_shared<int>(-1);
    auto downloadReqId = std::make_shared<int>(-1);
    QObject::connect(bridge, &MatteboxBridgeClient::bridgeEvent, list,
                     [bars, states, installedMap, status](const QString &name, const QJsonObject &data) {
                         if (name != QStringLiteral("downloadProgress")) {
                             return;
                         }
                         const QString id = data.value(QStringLiteral("model_id")).toString();
                         // 任务失败（没链接、下到网页、SHA256 对不上）走事件：
                         // 以前没人看这个状态，点了下载、失败了，界面一声不吭。
                         if (data.value(QStringLiteral("status")).toString() ==
                             QStringLiteral("error")) {
                             status->setText(QStringLiteral("下载失败：%1")
                                                 .arg(data.value(QStringLiteral("error")).toString()));
                             MatteBoxErrorLog::record(
                                 QStringLiteral("model"), QStringLiteral("下载模型"),
                                 QStringLiteral("DOWNLOAD_FAILED"),
                                 data.value(QStringLiteral("error")).toString());
                         }
                         // B9：下载完成要刷新行状态——以前只推 bar 到 100%，
                         // 状态 label 永远停在“未安装”，用户再点一次就
                         // 完整重下 141MB（SAM3 是 3.45GB）。
                         if (data.value(QStringLiteral("status")).toString() ==
                             QStringLiteral("done")) {
                             installedMap->insert(id, true);
                             if (QLabel *stateLabel = states->value(id, nullptr)) {
                                 stateLabel->setText(QStringLiteral("已安装"));
                             }
                             status->setText(QStringLiteral("下载完成：%1").arg(id));
                         }
                         QProgressBar *bar = bars->value(id, nullptr);
                         if (bar) {
                             const double total = data.value(QStringLiteral("total")).toDouble();
                             const double downloaded = data.value(QStringLiteral("downloaded")).toDouble();
                             if (total > 0) {
                                 // 总大小刚知道时（比如 Content-Length 到了）要把
                                 // 区间从 (0,0) 恢复成 (0,100)：不确定进度条
                                 // 会忽略 setValue，不恢复就永远转圈不显示百分比。
                                 if (bar->minimum() == 0 && bar->maximum() == 0) {
                                     bar->setRange(0, 100);
                                 }
                                 bar->setValue(qBound(0, data.value(QStringLiteral("percent")).toInt(), 100));
                                 bar->setFormat(QStringLiteral("%1%  %2 MB/s")
                                                    .arg(data.value(QStringLiteral("percent")).toDouble(), 0, 'f', 1)
                                                    .arg(data.value(QStringLiteral("speed_bps")).toDouble() / 1048576.0, 0, 'f', 1));
                             } else {
                                 // 总大小未知（size_mb 是 None 的模型）：百分比没有意义，
                                 // 显示已下载多少 MB，别一直显示 0%。
                                 bar->setRange(0, 0);  // 不确定进度条
                                 bar->setFormat(QStringLiteral("已下 %1 MB（总大小未知）  %2 MB/s")
                                                    .arg(downloaded / 1048576.0, 0, 'f', 1)
                                                    .arg(data.value(QStringLiteral("speed_bps")).toDouble() / 1048576.0, 0, 'f', 1));
                             }
                         }
                     });
    QObject::connect(bridge, &MatteboxBridgeClient::requestFinished, list,
                     [bridge, list, bars, states, installedMap, status, reqId, downloadReqId](int id, bool ok, const QJsonObject &payload) {
                         // 下载请求的回包（比如 SAM3 没过门控）：以前没人接，
                         // 点了下载没反应，也不知道为什么。
                         if (id == *downloadReqId && !ok) {
                             status->setText(QStringLiteral("下载失败：") +
                                             payload.value(QStringLiteral("message")).toString());
                             MatteBoxErrorLog::recordError(
                                 QStringLiteral("model"), QStringLiteral("下载模型"),
                                 payload);
                             return;
                         }
                         if (id != *reqId) {
                             return;  // 不是模型管理这次要的回包，别乱清列表。
                         }
                         if (!ok) {
                             status->setText(QStringLiteral("读模型列表失败：") +
                                             payload.value(QStringLiteral("message")).toString());
                             MatteBoxErrorLog::recordError(
                                 QStringLiteral("model"), QStringLiteral("读模型列表"),
                                 payload);
                             return;
                         }
                         const QJsonArray models = payload.value(QStringLiteral("models")).toArray();
                         // 先清 bars 再清列表：以前只清列表，bars 里留的是
                         // 已删 QProgressBar 的悬空指针，进度事件一来就
                         // 解引用，随机崩溃。状态 label 也一样要清。
                         bars->clear();
                         states->clear();
                         installedMap->clear();
                         list->clear();
                         for (const QJsonValue &v : models) {
                             const QJsonObject m = v.toObject();
                             const QString modelId = m.value(QStringLiteral("id")).toString();
                             const bool installed = m.value(QStringLiteral("installed")).toBool();
                             const bool hasUrl = !m.value(QStringLiteral("url")).toString().isEmpty();
                             // 每行是一个小 widget：名字 + 备注 + 状态 + 进度条。
                             // 以前是 setItemWidget(row, bar)，整行只剩一个
                             // 进度条，名字和备注全看不见。
                             auto *rowWidget = new QWidget(list);
                             auto *rowLayout = new QVBoxLayout(rowWidget);
                             rowLayout->setContentsMargins(Theme::dp(4), Theme::dp(4),
                                                          Theme::dp(4), Theme::dp(4));
                             auto *nameLabel = new QLabel(
                                 QStringLiteral("%1（%2）").arg(
                                     m.value(QStringLiteral("name")).toString(),
                                     m.value(QStringLiteral("remark")).toString()),
                                 rowWidget);
                             nameLabel->setWordWrap(true);
                             rowLayout->addWidget(nameLabel);
                             auto *stateLabel = new QLabel(
                                 installed ? QStringLiteral("已安装")
                                           : hasUrl ? QStringLiteral("未安装")
                                                    : QStringLiteral("未安装，需手动下载"),
                                 rowWidget);
                             rowLayout->addWidget(stateLabel);
                             states->insert(modelId, stateLabel);
                             installedMap->insert(modelId, installed);
                             auto *bar = new QProgressBar(rowWidget);
                             bar->setRange(0, 100);
                             bar->setValue(installed ? 100 : 0);
                             rowLayout->addWidget(bar);
                             auto *row = new QListWidgetItem(list);
                             row->setData(Qt::UserRole, modelId);
                             row->setData(Qt::UserRole + 1,
                                          m.value(QStringLiteral("url")).toString());
                             row->setData(Qt::UserRole + 2,
                                          m.value(QStringLiteral("module")).toString());
                             row->setSizeHint(rowWidget->sizeHint());
                             list->setItemWidget(row, rowWidget);
                             bars->insert(modelId, bar);
                         }
                         status->setText(QStringLiteral("共 %1 个模型。点一行再点下面的“下载选中模型”。")
                                             .arg(models.size()));
                     });
    auto *downloadButton = new ActionButton(
        new QAction(QStringLiteral("下载选中模型"), body), QString(), 0, body);
    downloadButton->setToolTip(QStringLiteral("下载列表里选中的那个模型。"));
    QObject::connect(downloadButton, &ActionButton::clicked, list, [bridge, list, status, installedMap, downloadReqId] {
        QListWidgetItem *current = list->currentItem();
        if (!current) {
            return;
        }
        // B9：已经装好了就别重下——以前点了就完整重下一次。
        if (installedMap->value(current->data(Qt::UserRole).toString(), false)) {
            status->setText(QStringLiteral("这个模型已经装好了，不用重下。"));
            return;
        }
        // 没有直接下载链接的模型（仓库主页不是文件链接，见模型目录）：
        // 点了也没用，以前是发给桥再报错，现在直接在界面上讲清楚。
        if (current->data(Qt::UserRole + 1).toString().isEmpty()) {
            status->setText(QStringLiteral("这个模型没有直接下载链接，请手动下载后放到 models/%1/ 里。")
                                .arg(current->data(Qt::UserRole + 2).toString()));
            return;
        }
        QJsonObject params;
        params[QStringLiteral("window")] = QStringLiteral("模型管理");
        params[QStringLiteral("model_id")] = current->data(Qt::UserRole).toString();
        *downloadReqId = bridge->sendRequest(QStringLiteral("downloadModel"), params);
    });
    layout->addWidget(downloadButton);
    // 停止下载 + 导出日志（CC 2026-12-10 决定，每个窗口都要有“导出日志”按钮）。
    // 下载不锁导航（后台跑），所以停止下载走下载器自己的 cancelDownload，
    // 不走长任务的 stopTask；下了一半的 .part 文件留着，下次能断点续传。
    auto *buttonRow = new QHBoxLayout();
    auto *stopDownloadButton = new ActionButton(
        new QAction(QStringLiteral("停止下载"), body), QString(), 0, body);
    stopDownloadButton->setToolTip(
        QStringLiteral("停掉选中模型的下载：下了一半的 .part 文件留着，下次能断点续传。"));
    QObject::connect(stopDownloadButton, &ActionButton::clicked, list,
                     [bridge, list, status] {
                         QListWidgetItem *current = list->currentItem();
                         if (!current) {
                             status->setText(QStringLiteral("先选一行，再点停止下载。"));
                             return;
                         }
                         QJsonObject params;
                         params[QStringLiteral("window")] = QStringLiteral("模型管理");
                         params[QStringLiteral("model_id")] =
                             current->data(Qt::UserRole).toString();
                         if (bridge->sendRequest(QStringLiteral("cancelDownload"),
                                                 params) == -1) {
                             status->setText(QStringLiteral("停不下来：桥正忙，等一下再点。"));
                         } else {
                             status->setText(QStringLiteral("正在停下载…"));
                         }
                     });
    buttonRow->addWidget(stopDownloadButton);
    auto *exportLogButton = new ActionButton(
        new QAction(QStringLiteral("导出日志"), body), QString(), 0, body);
    exportLogButton->setToolTip(
        QStringLiteral("导出模型管理窗口的出错日志（只导错的，成功的日志不导）。\n"
                       "一条出错日志都没有时，会提示“这个窗口没有出错日志”，不会导出空文件。"));
    QObject::connect(exportLogButton, &ActionButton::clicked, body,
                     [body, status] {
                         const QString message = MatteBoxErrorLog::exportLog(
                             QStringLiteral("model"), body);
                         if (!message.isEmpty()) {
                             status->setText(message);
                         }
                     });
    buttonRow->addWidget(exportLogButton);
    buttonRow->addStretch();
    layout->addLayout(buttonRow);
    {
        QJsonObject params;
        params[QStringLiteral("window")] = QStringLiteral("模型管理");
        *reqId = bridge->sendRequest(QStringLiteral("getModelStatus"), params);
    }
    return body;
}

}  // namespace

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
    m_navigation->setCollapsed(true);

    setMinimumSize(640 + shadowInset() * 2, 278 + shadowInset() * 2);
    setInitialSize(QSize(989, Theme::dp(604) + titleBar()->height() +
                                  shadowInset() * 2));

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
    // 以前没人调 setPageAvailable，缺模块也能点进去，到跑的时候才报错。
    auto startupReqId = std::make_shared<int>(-1);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            [this, startupReqId](int id, bool ok, const QJsonObject &payload) {
                if (id != *startupReqId) {
                    return;
                }
                if (!ok) {
                    // B4：以前 listModules 失败就静默 return，缺模块的页
                    // 照常能进，到跑的时候才报错。现在明确提示。
                    AppToast::show(this, tr("读模块列表失败：%1，缺模块的页可能没置灰。")
                                       .arg(payload.value(QStringLiteral("message")).toString()),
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
                if (m_page >= 0 && !m_navigation->pageAvailable(m_page)) {
                    showPage(SideNavigation::ImportPage);
                }
            });
    *startupReqId = m_bridge->sendRequest(QStringLiteral("listModules"), {});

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
        case SideNavigation::ImportPage:
            content = new ImportPage(m_bridge, m_project, m_viewport);
            break;
        case SideNavigation::SelectPage:
            content = new SelectPage(m_bridge, m_project, m_viewport);
            break;
        case SideNavigation::MattePage:
            content = new MattePage(m_bridge, m_project, m_viewport);
            break;
        case SideNavigation::RefinePage:
            content = new RefinePage(m_bridge, m_project, m_viewport);
            break;
        case SideNavigation::ExportPage:
            content = new ExportPage(m_bridge, m_project, m_viewport);
            break;
        case SideNavigation::TemplateDemoPage: {
            // 模板原样文件浏览器：不改功能、不改样式，懒加载。
            // 只在外面包一层工具栏，放“导出日志”按钮（CC 2026-12-10 决定：
            // 每个窗口都要有导出日志按钮，位置要明显）。模板演示页没有
            // AI 任务，所以没有停止按钮；FilesPage 本身一个字都不改。
            auto *wrapper = new QWidget(m_viewport);
            auto *wrapLayout = new QVBoxLayout(wrapper);
            wrapLayout->setContentsMargins(0, 0, 0, 0);
            auto *barRow = new QHBoxLayout();
            auto *tip = new QLabel(
                tr("模板演示页是模板原样的文件浏览器，没有 AI 任务，所以没有停止按钮；只有“导出日志”按钮。"),
                wrapper);
            tip->setWordWrap(true);
            barRow->addWidget(tip, 1);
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
    ChildWindowHost::forOwner(this)->open(
        "model-manager", tr("模型管理"),
        [this] { return buildModelManagerBody(m_bridge, this); });
}

void MatteBoxMainWindow::showSavedState() {
    FramelessWindow::showSavedState();
}

void MatteBoxMainWindow::closeEvent(QCloseEvent *event) {
    if (m_bridge) {
        m_bridge->stop();
    }
    FramelessWindow::closeEvent(event);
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
