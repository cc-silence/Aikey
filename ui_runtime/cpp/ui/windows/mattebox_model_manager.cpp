// MatteBox：模型管理窗口实现（从 mattebox_main_window.cpp 拆出来，
// 第 27 轮文件分工：主窗口只管壳，模型管理单独成文件）。

#include "mattebox_model_manager.h"

#include "../controls/action_button.h"
#include "../controls/app_toast.h"
#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../theme/icons.h"
#include "../theme/theme.h"

#include "../controls/task_progress.h"
#include <QAction>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>
#include <QHBoxLayout>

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
    // 控制门禁：进度条归 TaskProgress 管，不准自己建原生进度条。
    auto bars = std::make_shared<QMap<QString, TaskProgress *>>();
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
                         TaskProgress *bar = bars->value(id, nullptr);
                         if (bar) {
                             const double total = data.value(QStringLiteral("total")).toDouble();
                             const double downloaded = data.value(QStringLiteral("downloaded")).toDouble();
                             const double speed = data.value(QStringLiteral("speed_bps")).toDouble() / 1000000.0;
                             if (total > 0) {
                                 bar->setProgress(qBound(0, data.value(QStringLiteral("percent")).toInt(), 100), 100);
                                 // TaskProgress 右边只显示百分比，速度和已下多少
                                 // 放 tooltip 里（鼠标悬停能看到），不丢信息。
                                 bar->setToolTip(QStringLiteral("已下 %1 / 共 %2 MB，%3 MB/s")
                                                     .arg(downloaded / 1000000.0, 0, 'f', 1)
                                                     .arg(total / 1000000.0, 0, 'f', 1)
                                                     .arg(speed, 0, 'f', 1));
                             } else {
                                 // 总大小未知（size_mb 是 None 的模型）：百分比没有意义，
                                 // TaskProgress 没总量时显示 pending 文字，直接写已下多少。
                                 bar->setPendingText(QStringLiteral("已下 %1 MB  %2 MB/s")
                                                         .arg(downloaded / 1000000.0, 0, 'f', 1)
                                                         .arg(speed, 0, 'f', 1));
                                 bar->setProgress(0, 0);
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
                             auto *bar = new TaskProgress(rowWidget);
                             bar->setProgress(installed ? 100 : 0, 100);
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
        // C-m4：没选中行时点下载以前一声不吭——现在状态栏明说先点一行。
        if (!current) {
            status->setText(QStringLiteral("先点一行选中要下载的模型，再点下载。"));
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
        // C-m4：桥忙时 sendRequest 回 -1，以前静默——现在提示等一下再点。
        *downloadReqId = bridge->sendRequest(QStringLiteral("downloadModel"), params);
        if (*downloadReqId == -1) {
            status->setText(QStringLiteral("桥正忙，等一下再点下载。"));
        }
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
        // D-9：打开窗口时桥忙、模型列表发不出去，以前状态栏一直停在
        // “正在读模型列表…”——现在明说桥正忙，关了窗口重开会再问一次。
        *reqId = bridge->sendRequest(QStringLiteral("getModelStatus"), params);
        if (*reqId == -1) {
            status->setText(QStringLiteral("桥正忙，模型列表没读到：等一下，关了窗口重开再试。"));
        }
    }
    return body;
}
