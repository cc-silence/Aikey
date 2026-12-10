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
    auto reqId = std::make_shared<int>(-1);
    QObject::connect(bridge, &MatteboxBridgeClient::bridgeEvent, list,
                     [bars](const QString &name, const QJsonObject &data) {
                         if (name != QStringLiteral("downloadProgress")) {
                             return;
                         }
                         const QString id = data.value(QStringLiteral("model_id")).toString();
                         QProgressBar *bar = bars->value(id, nullptr);
                         if (bar) {
                             bar->setValue(qBound(0, data.value(QStringLiteral("percent")).toInt(), 100));
                             bar->setFormat(QStringLiteral("%1%  %2 MB/s")
                                                .arg(data.value(QStringLiteral("percent")).toDouble(), 0, 'f', 1)
                                                .arg(data.value(QStringLiteral("speed_bps")).toDouble() / 1048576.0, 0, 'f', 1));
                         }
                     });
    QObject::connect(bridge, &MatteboxBridgeClient::requestFinished, list,
                     [bridge, list, bars, status, reqId](int id, bool ok, const QJsonObject &payload) {
                         if (id != *reqId) {
                             return;  // 不是模型管理这次要的回包，别乱清列表。
                         }
                         if (!ok) {
                             status->setText(QStringLiteral("读模型列表失败：") +
                                             payload.value(QStringLiteral("message")).toString());
                             return;
                         }
                         const QJsonArray models = payload.value(QStringLiteral("models")).toArray();
                         list->clear();
                         for (const QJsonValue &v : models) {
                             const QJsonObject m = v.toObject();
                             const QString modelId = m.value(QStringLiteral("id")).toString();
                             const bool installed = m.value(QStringLiteral("installed")).toBool();
                             const QString text = QStringLiteral("%1（%2）— %3")
                                                      .arg(m.value(QStringLiteral("name")).toString(),
                                                           m.value(QStringLiteral("remark")).toString(),
                                                           installed ? QStringLiteral("已安装")
                                                                     : QStringLiteral("未安装"));
                             auto *row = new QListWidgetItem(text, list);
                             row->setData(Qt::UserRole, modelId);
                             auto *bar = new QProgressBar(list);
                             bar->setRange(0, 100);
                             bar->setValue(installed ? 100 : 0);
                             bars->insert(modelId, bar);
                             list->setItemWidget(row, bar);
                         }
                         status->setText(QStringLiteral("共 %1 个模型。点一行再点下面的“下载选中模型”。")
                                             .arg(models.size()));
                     });
    auto *downloadButton = new ActionButton(
        new QAction(QStringLiteral("下载选中模型"), body), QString(), 0, body);
    downloadButton->setToolTip(QStringLiteral("下载列表里选中的那个模型。"));
    QObject::connect(downloadButton, &ActionButton::clicked, list, [bridge, list] {
        QListWidgetItem *current = list->currentItem();
        if (!current) {
            return;
        }
        QJsonObject params;
        params[QStringLiteral("model_id")] = current->data(Qt::UserRole).toString();
        bridge->sendRequest(QStringLiteral("downloadModel"), params);
    });
    layout->addWidget(downloadButton);
    *reqId = bridge->sendRequest(QStringLiteral("getModelStatus"), {});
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

void MatteBoxMainWindow::navigateToPage(int page) {
    if (page < 0 || page >= SideNavigation::PageCount) {
        return;
    }
    if (m_splitter) {
        m_splitter->setNavigationVisible(true);
    }
    showPage(page);
}

void MatteBoxMainWindow::showPage(int page) {
    if (page < 0 || page >= SideNavigation::PageCount ||
        (page == m_page && m_viewport->widget())) {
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
        case SideNavigation::TemplateDemoPage:
            // 模板原样文件浏览器：不改功能、不改样式，懒加载。
            content = new FilesPage(m_viewport, nullptr, true,
                                    FilesPage::Presentation::Browser, nullptr, false);
            break;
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

void MatteBoxMainWindow::openSettingsWindow() {
    ChildWindowHost::forOwner(this)->open(
        "settings", tr("设置"),
        [] {
            auto *body = new QWidget;
            auto *layout = new QVBoxLayout(body);
            layout->setContentsMargins(Theme::dp(16), Theme::dp(16),
                                       Theme::dp(16), Theme::dp(16));
            auto *label = new QLabel(
                tr("设置（Phase 1）\n\n"
                   "语言：中文（界面已全中文）。\n"
                   "主题和缩放：跟模板走，标题栏月亮/太阳按钮切换亮/暗。\n"
                   "模型下载源、并行数、输出目录：在模型管理和导出页里改。\n"
                   "更多设置页是 Phase 2。"));
            label->setWordWrap(true);
            layout->addWidget(label);
            layout->addStretch();
            return body;
        });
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
    AppToast::show(this, message, AppToast::Level::Error);
}

void MatteBoxMainWindow::onBridgeEvent(const QString &name, const QJsonObject &data) {
    Q_UNUSED(name)
    Q_UNUSED(data)
    // 模型管理窗口自己连 bridgeEvent 更新进度条；主窗口这里不额外处理。
}
