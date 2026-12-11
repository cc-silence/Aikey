// MatteBox：模型管理窗口实现（从 mattebox_main_window.cpp 拆出来，
// 第 27 轮文件分工：主窗口只管壳，模型管理单独成文件）。
//
// 界面重设计（CC 2026-12-10 晚上批准）：模型管理是一个单独的弹窗，
// 不在左导航里，也不在每个功能页里。顶部菜单栏“模型管理”点开它。
// 弹窗里按功能分卡片，一张卡就是一个功能要用的模型：
// 粗选模型卡（SAM2.1 各档）、抠像模型卡（MatAnyone 2 / MatAnyone / RVM）、
// 精修模型卡（ViTMatte 各档），其他模型（SAM3、EfficientTAM 等）放“其他模型”卡。
// 每行一个模型：名字、大小、备注、装没装、进度条 + 百分比 + 已下/共多少 +
// 速度，右边是自己的“下载”按钮，可以同时下多个。
// 关了弹窗下载还在后台跑：下载在 Python 桥进程里，不在界面里，
// 关窗口只销毁界面，不停下载。

#include "mattebox_model_manager.h"

#include "../controls/action_button.h"
#include "../controls/app_toast.h"
#include "../pages/mattebox_param_card.h"
#include "../pages/mattebox_page_utils.h"
#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../theme/icons.h"
#include "../theme/theme.h"

#include "../controls/task_progress.h"
#include <QAction>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <memory>

namespace {

// 一张功能卡里的一行模型：名字 + 状态 + 进度 + 自己的下载按钮。
struct ModelRow {
    QString id;
    QString url;
    QString module;
    QLabel *remarkLabel = nullptr;
    QLabel *stateLabel = nullptr;
    QLabel *progressLabel = nullptr;
    TaskProgress *bar = nullptr;
    ActionButton *downloadButton = nullptr;
    QAction *downloadAction = nullptr;
    bool installed = false;
    bool downloading = false;
};

QString formatSizeMb(double bytes) {
    return QStringLiteral("%1MB").arg(bytes / 1000000.0, 0, 'f', 1);
}

}  // namespace

QWidget *buildModelManagerBody(MatteboxBridgeClient *bridge, QWidget *host) {
    auto *body = new QWidget;
    auto *layout = new QVBoxLayout(body);
    layout->setContentsMargins(Theme::dp(16), Theme::dp(16), Theme::dp(16), Theme::dp(16));
    // 开头不写“模型管理”四个字：弹窗标题栏已经是“模型管理”，再写
    // 一遍就是重复标题。
    auto *title = new QLabel(
        QStringLiteral("每个功能一张卡片，点“下载”就下，可以同时下多个，"
                       "进度条显示百分比、已下多少和速度。\n"
                       "先走国外直链（GitHub / Hugging Face 官方），不通自动换国内镜像。\n"
                       "下完放在 models/<模块>/ 里；SAM3 要先在 Hugging Face 申请权限并登录。\n"
                       "关了这个窗口，下载还在后台跑，不会断。"));
    title->setWordWrap(true);
    layout->addWidget(title);

    auto *status = new QLabel(QStringLiteral("正在读模型列表…"), body);
    status->setWordWrap(true);  // 状态文字长，窄窗口时换行，别被裁掉。

    // 四张功能卡并排（窄窗口时横向滚动，别把卡挤扁）。
    auto *scroll = new QScrollArea(body);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    // 纵向滚动条常驻：17 个模型肯定超高，滚动条后出现会把视口挤窄
    // 约 14 像素，换行高度却是按没滚动条的宽度算的，备注每行最后
    // 一个字会被裁掉（截图里“只适合快速试”少了个“试”）。
    auto *cardsBody = new QWidget(scroll);
    auto *cardsLayout = new QHBoxLayout(cardsBody);
    cardsLayout->setContentsMargins(0, 0, 0, 0);
    cardsLayout->setSpacing(12);
    cardsLayout->setAlignment(Qt::AlignTop);
    struct CardSlot {
        QString module;
        QVBoxLayout *content = nullptr;
    };
    // 卡的顺序就是用的顺序：粗选 → 抠像 → 精修 → 其他。
    QList<CardSlot> cards;
    const QList<QPair<QString, QString>> cardDefs = {
        {QStringLiteral("sam2"), QStringLiteral("粗选模型")},
        {QStringLiteral("matanyone2"), QStringLiteral("抠像模型")},
        {QStringLiteral("vitmatte"), QStringLiteral("精修模型")},
        {QStringLiteral("other"), QStringLiteral("其他模型")},
    };
    for (const auto &def : cardDefs) {
        QVBoxLayout *content = nullptr;
        auto *card = PageShared::makeParamCard(def.second, cardsBody, &content);
        // 卡最少 270 宽：4 张 + 间距 = 1116，弹窗内容区约 1164 宽刚好
        // 放得下。原来 300 宽要 1236，放不下，最后一张卡被横向挤出
        // 弹窗，名字也被裁掉一半（截图里其他模型卡只剩一半）。
        card->setMinimumWidth(270);
        cardsLayout->addWidget(card);
        cards.append({def.first, content});
    }
    cardsLayout->addStretch();
    scroll->setWidget(cardsBody);
    layout->addWidget(scroll, 1);

    // 每行模型的状态都按 id 存一份，桥的下载事件来了更新对应的那行。
    // shared_ptr：窗口关了、连接断了就一起释放，不留泄漏。
    auto rows = std::make_shared<QMap<QString, ModelRow>>();
    auto reqId = std::make_shared<int>(-1);
    // 重开弹窗时恢复进行中的下载状态：getDownloadStatus 的请求 id。
    // 下载在桥进程里跑，关弹窗不停；但重开时只问 getModelStatus 的话，
    // 进行中的下载会显示成“0% · 等待下载”，直到下一个 downloadProgress
    // 事件才恢复——现在重开就问一次，把状态补回来。
    auto dlReqId = std::make_shared<int>(-1);

    QObject::connect(bridge, &MatteboxBridgeClient::bridgeEvent, body,
                     [rows, status](const QString &name, const QJsonObject &data) {
                         if (name != QStringLiteral("downloadProgress")) {
                             return;
                         }
                         const QString id = data.value(QStringLiteral("model_id")).toString();
                         auto it = rows->find(id);
                         if (it == rows->end()) {
                             return;
                         }
                         ModelRow &row = *it;
                         const QString state = data.value(QStringLiteral("status")).toString();
                         if (state == QStringLiteral("error")) {
                             row.downloading = false;
                             if (row.downloadAction) {
                                 row.downloadAction->setText(QStringLiteral("下载"));
                                 row.downloadAction->setEnabled(true);
                             }
                             status->setText(QStringLiteral("下载失败：%1")
                                                 .arg(data.value(QStringLiteral("error")).toString()));
                             MatteBoxErrorLog::record(
                                 QStringLiteral("model"), QStringLiteral("下载模型"),
                                 QStringLiteral("DOWNLOAD_FAILED"),
                                 data.value(QStringLiteral("error")).toString());
                             return;
                         }
                         const double total = data.value(QStringLiteral("total")).toDouble();
                         const double downloaded = data.value(QStringLiteral("downloaded")).toDouble();
                         const double speed = data.value(QStringLiteral("speed_bps")).toDouble() / 1000000.0;
                         // 注意：桥发来的 percent 是小数（44.1 这种），
                        // QJsonValue::toInt() 碰上小数直接返回 0（不转换），
                        // 所以进度一直卡在 0%。必须先 toDouble 再转 int。
                        const int percent = qBound(
                            0, static_cast<int>(data.value(QStringLiteral("percent")).toDouble()), 100);
                         if (state == QStringLiteral("done")) {
                             row.installed = true;
                             row.downloading = false;
                             if (row.stateLabel) {
                                 row.stateLabel->setText(QStringLiteral("已安装"));
                             }
                             if (row.downloadAction) {
                                 row.downloadAction->setText(QStringLiteral("已安装"));
                                 row.downloadAction->setEnabled(false);
                             }
                             if (row.bar) {
                                 row.bar->setProgress(100, 100);
                             }
                             if (row.progressLabel) {
                                 row.progressLabel->setText(
                                     QStringLiteral("100% · %1/%2").arg(formatSizeMb(downloaded))
                                                                   .arg(formatSizeMb(total)));
                             }
                             status->setText(QStringLiteral("下载完成：%1").arg(id));
                             return;
                         }
                         if (row.bar) {
                             if (total > 0) {
                                 row.bar->setProgress(qBound(0, percent, 100), 100);
                             } else {
                                 row.bar->setPendingText(
                                     QStringLiteral("已下 %1 · %2 MB/s")
                                         .arg(formatSizeMb(downloaded)).arg(speed, 0, 'f', 1));
                                 row.bar->setProgress(0, 0);
                             }
                         }
                         if (row.progressLabel) {
                             if (total > 0) {
                                 row.progressLabel->setText(
                                     QStringLiteral("%1% · %2/%3 · %4 MB/s")
                                         .arg(percent)
                                         .arg(formatSizeMb(downloaded))
                                         .arg(formatSizeMb(total))
                                         .arg(speed, 0, 'f', 1));
                             } else {
                                 row.progressLabel->setText(
                                     QStringLiteral("已下 %1 · %2 MB/s")
                                         .arg(formatSizeMb(downloaded))
                                         .arg(speed, 0, 'f', 1));
                             }
                         }
                     });

    QObject::connect(bridge, &MatteboxBridgeClient::requestFinished, body,
                     [bridge, body, cards, rows, status, reqId, dlReqId](int id, bool ok, const QJsonObject &payload) {
                         if (id == *dlReqId) {
                             // 重开弹窗恢复进行中的下载：每行按状态补回进度和按钮。
                             if (!ok) {
                                 return;  // 问不到就先不管，等 downloadProgress 事件来。
                             }
                             const QJsonObject downloads = payload.value(QStringLiteral("downloads")).toObject();
                             for (auto it = downloads.constBegin(); it != downloads.constEnd(); ++it) {
                                 auto rowIt = rows->find(it.key());
                                 if (rowIt == rows->end()) {
                                     continue;
                                 }
                                 ModelRow &row = *rowIt;
                                 const QJsonObject st = it.value().toObject();
                                 const QString dlState = st.value(QStringLiteral("status")).toString();
                                 if (dlState != QStringLiteral("downloading") &&
                                     dlState != QStringLiteral("queued")) {
                                     continue;
                                 }
                                 row.downloading = true;
                                 const double total = st.value(QStringLiteral("total")).toDouble();
                                 const double downloaded = st.value(QStringLiteral("downloaded")).toDouble();
                                 const double speed = st.value(QStringLiteral("speed_bps")).toDouble() / 1000000.0;
                                 const int percent = total > 0
                                     ? qBound(0, static_cast<int>(downloaded * 100 / total), 100) : 0;
                                 if (row.stateLabel) {
                                     row.stateLabel->setText(dlState == QStringLiteral("queued")
                                         ? QStringLiteral("排队中") : QStringLiteral("下载中"));
                                 }
                                 if (row.downloadAction) {
                                     row.downloadAction->setText(QStringLiteral("停止"));
                                     row.downloadAction->setEnabled(true);
                                 }
                                 if (row.bar) {
                                     if (total > 0) {
                                         row.bar->setProgress(percent, 100);
                                     } else {
                                         row.bar->setPendingText(
                                             QStringLiteral("已下 %1 · %2 MB/s")
                                                 .arg(formatSizeMb(downloaded)).arg(speed, 0, 'f', 1));
                                         row.bar->setProgress(0, 0);
                                     }
                                 }
                                 if (row.progressLabel) {
                                     row.progressLabel->setText(
                                         total > 0
                                             ? QStringLiteral("%1% · %2/%3 · %4 MB/s")
                                                   .arg(percent)
                                                   .arg(formatSizeMb(downloaded))
                                                   .arg(formatSizeMb(total))
                                                   .arg(speed, 0, 'f', 1)
                                             : QStringLiteral("已下 %1 · %2 MB/s")
                                                   .arg(formatSizeMb(downloaded))
                                                   .arg(speed, 0, 'f', 1));
                                 }
                             }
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
                         // 先清旧行再建新行：进度条/状态 label 都按 id 重建，
                         // 别留已删 widget 的悬空指针（以前 QListWidget 版
                         // 就在这里崩过一次）。
                         rows->clear();
                         for (const CardSlot &slot : cards) {
                             QLayoutItem *item = nullptr;
                             while ((item = slot.content->takeAt(0)) != nullptr) {
                                 delete item->widget();
                                 delete item;
                             }
                         }
                         auto cardFor = [&cards](const QString &module) {
                             for (const CardSlot &slot : cards) {
                                 if (slot.module == module) {
                                     return slot.content;
                                 }
                             }
                             return cards.last().content;  // 其他模型卡
                         };
                         for (const QJsonValue &v : models) {
                             const QJsonObject m = v.toObject();
                             const QString modelId = m.value(QStringLiteral("id")).toString();
                             const bool installed = m.value(QStringLiteral("installed")).toBool();
                             const bool hasUrl = !m.value(QStringLiteral("url")).toString().isEmpty();
                             auto *rowWidget = new QWidget;
                             auto *rowLayout = new QVBoxLayout(rowWidget);
                             rowLayout->setContentsMargins(4, 4, 4, 4);
                             rowLayout->setSpacing(2);
                             // 名字和备注分两个标签：名字是长英文（sam2.1_hiera_tiny
                             // 这种不断词的长串），备注是中文。原来拼成一个标签换行，
                             // QLabel 换行高度对长英文词算不对，名字只显示两行就被
                             // 纵向裁掉（截图里“速度最快，画”后面就没了）。拆开后
                             // 备注纯中文、处处能断行，高度算得准。
                             auto *nameLabel = new QLabel(
                                 m.value(QStringLiteral("name")).toString(), rowWidget);
                             rowLayout->addWidget(nameLabel);
                             // 大小单独一列（不是只藏在备注文字里）：从桥的
                             // size_mb 读，十进制 MB，和备注里的“约156MB”一致。
                             const double sizeMb = m.value(QStringLiteral("size_mb")).toDouble();
                             auto *sizeLabel = new QLabel(
                                 sizeMb > 0
                                     ? QStringLiteral("大小：约%1MB").arg(sizeMb, 0, 'f', 0)
                                     : QStringLiteral("大小：未知"), rowWidget);
                             rowLayout->addWidget(sizeLabel);
                             auto *remarkLabel = new QLabel(
                                 m.value(QStringLiteral("remark")).toString(), rowWidget);
                             remarkLabel->setWordWrap(true);
                             rowLayout->addWidget(remarkLabel);
                             auto *stateLabel = new QLabel(
                                 installed ? QStringLiteral("已安装")
                                           : hasUrl ? QStringLiteral("未安装")
                                                    : QStringLiteral("未安装，需手动下载"),
                                 rowWidget);
                             rowLayout->addWidget(stateLabel);
                             auto *bar = new TaskProgress(rowWidget);
                             bar->setProgress(installed ? 100 : 0, 100);
                             rowLayout->addWidget(bar);
                             auto *progressLabel = new QLabel(
                                 installed ? QStringLiteral("100% · 已安装")
                                           : QStringLiteral("0% · 等待下载"),
                                 rowWidget);
                             rowLayout->addWidget(progressLabel);
                             QAction *downloadAction = nullptr;
                             auto *downloadButton = PageShared::makeButton(
                                 &downloadAction,
                                 installed ? QStringLiteral("已安装")
                                           : hasUrl ? QStringLiteral("下载")
                                                    : QStringLiteral("手动下载"),
                                 installed ? QStringLiteral("这个模型已经装好了，不用重下。")
                                           : hasUrl ? QStringLiteral("下载这个模型，可以同时下多个。")
                                                    : QStringLiteral("这个模型没有直接下载链接，请手动下载后放到 models/%1/ 里。")
                                                          .arg(m.value(QStringLiteral("module")).toString()),
                                 installed ? false : hasUrl, rowWidget);
                             rowLayout->addWidget(downloadButton);
                             ModelRow row;
                             row.remarkLabel = remarkLabel;
                             row.id = modelId;
                             row.url = m.value(QStringLiteral("url")).toString();
                             row.module = m.value(QStringLiteral("module")).toString();
                             row.stateLabel = stateLabel;
                             row.progressLabel = progressLabel;
                             row.bar = bar;
                             row.downloadButton = downloadButton;
                             row.downloadAction = downloadAction;
                             row.installed = installed;
                             rows->insert(modelId, row);
                             // 每行自己的下载按钮：点一下就下，再点一下是停止
                             // （下了一半的 .part 文件留着，下次能断点续传）。
                             // 关了弹窗下载还在后台跑：下载在桥进程里，不在界面里。
                             QObject::connect(downloadButton, &ActionButton::clicked, body,
                                              [bridge, rows, status, modelId] {
                                                  auto it = rows->find(modelId);
                                                  if (it == rows->end()) {
                                                      return;
                                                  }
                                                  ModelRow &row = *it;
                                                  if (row.downloading) {
                                                      QJsonObject params;
                                                      params[QStringLiteral("window")] = QStringLiteral("模型管理");
                                                      params[QStringLiteral("model_id")] = modelId;
                                                      if (bridge->sendRequest(QStringLiteral("cancelDownload"),
                                                                              params) == -1) {
                                                          status->setText(QStringLiteral("停不下来：桥正忙，等一下再点。"));
                                                      } else {
                                                          row.downloading = false;
                                                          if (row.downloadAction) {
                                                              row.downloadAction->setText(QStringLiteral("下载"));
                                                          }
                                                          status->setText(QStringLiteral("正在停下载…"));
                                                      }
                                                      return;
                                                  }
                                                  if (row.installed) {
                                                      status->setText(QStringLiteral("这个模型已经装好了，不用重下。"));
                                                      return;
                                                  }
                                                  QJsonObject params;
                                                  params[QStringLiteral("window")] = QStringLiteral("模型管理");
                                                  params[QStringLiteral("model_id")] = modelId;
                                                  if (bridge->sendRequest(QStringLiteral("downloadModel"),
                                                                          params) == -1) {
                                                      status->setText(QStringLiteral("桥正忙，等一下再点下载。"));
                                                      return;
                                                  }
                                                  row.downloading = true;
                                                  if (row.downloadAction) {
                                                      row.downloadAction->setText(QStringLiteral("停止"));
                                                  }
                                                  status->setText(QStringLiteral("开始下载：%1").arg(modelId));
                                              });
                             cardFor(m.value(QStringLiteral("module")).toString())
                                 ->addWidget(rowWidget);
                         }
                         status->setText(QStringLiteral("共 %1 个模型。点每行自己的“下载”就下，"
                                                        "可以同时下多个；关了窗口下载还在后台跑。")
                                             .arg(models.size()));
                         // 行建好了，问一次进行中的下载状态：重开弹窗时
                         // 把后台还在下的进度补回来（见上面 dlReqId 分支）。
                         *dlReqId = bridge->sendRequest(QStringLiteral("getDownloadStatus"), {});
                         // 备注换行高度实测补齐：QLabel 换行高度在多层嵌套布局
                         // 里算不准，备注每行最后一个字会被裁掉（“只适合快速
                         // 试”少了个“试”）。行建好、布局跑完后按标签实际宽度
                         // 重算一次换行高度，不够就补最小高度，只长不短。
                         QTimer::singleShot(0, body, [rows] {
                             for (auto &row : *rows) {
                                 if (!row.remarkLabel) {
                                     continue;
                                 }
                                 const int w = row.remarkLabel->width();
                                 if (w <= 0) {
                                     continue;
                                 }
                                 const int need = row.remarkLabel->fontMetrics().boundingRect(
                                     QRect(0, 0, w, 100000), Qt::TextWordWrap,
                                     row.remarkLabel->text()).height();
                                 if (need > row.remarkLabel->height()) {
                                     row.remarkLabel->setMinimumHeight(need);
                                 }
                             }
                         });
                     });

    // 导出日志（CC 2026-12-10 决定，每个窗口都要有“导出日志”按钮）。
    auto *buttonRow = new QHBoxLayout();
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
    layout->addWidget(status);
    {
        QJsonObject params;
        params[QStringLiteral("window")] = QStringLiteral("模型管理");
        // 打开窗口时桥忙、模型列表发不出去，以前状态栏一直停在
        // “正在读模型列表…”——现在明说桥正忙，关了窗口重开会再问一次。
        *reqId = bridge->sendRequest(QStringLiteral("getModelStatus"), params);
        if (*reqId == -1) {
            status->setText(QStringLiteral("桥正忙，模型列表没读到：等一下，关了窗口重开再试。"));
        }
    }
    return body;
}
