// MatteBox：模型管理窗口实现（从 mattebox_main_window.cpp 拆出来，
// 第 27 轮文件分工：主窗口只管壳，模型管理单独成文件）。
//
// 界面重设计（CC 2026-12-10 晚上批准）：模型管理是一个单独的弹窗，
// 不在左导航里，也不在每个功能页里。顶部菜单栏“模型管理”点开它。
// 按参考图做成干净弹窗：上面只留一行“每个功能一张卡片，点下载即可”，
// 下面三张卡：粗选模型 / 抠像模型 / 精修模型（RVM 也算抠像，
// 和 MatAnyone 放一张卡；没有第四张“其他模型”卡）。
// 每行模型就一行：名字 + 大小，右边是蓝色“下载”按钮或绿色“已安装”标；
// 下面是进度条 + 百分比 + 已下多少/总量，未开始显示“等待下载 · 0MB/总量”。
// 底部只有“取消”“关闭”两个按钮。长介绍文字全部拿掉，说明放进
// 每行模型 / 每个按钮的鼠标悬浮提示里。
// 大卡里再分子组（CC 2026-12-11 12:24）：同一家族的模型放一个小组，
// 组标题写明“同组选一个就行”，别让用户以为全都要下；小组是视觉上的
// 子分组，不是再套一层大卡片。名字太长不断词的长串换行显示全名，
// 不截成 …。
// 不同家族之间加分割线（CC 2026-12-11 14:55）：同一张卡里
// 不同家族的小组之间放一条模板 Separator 细线；同一家族内部
// 的不同尺寸/版本之间不用分割线。
// 关了弹窗下载还在后台跑：下载在 Python 桥进程里，不在界面里，
// 关窗口只销毁界面，不停下载。
//
// 黑方块修复：滚动区视口默认按调色板底色（近黑）填底，和弹窗的
// 深灰底对不上，窗口下面就多一块黑色方形。视口和滚动区本身都
// 不填底，透出弹窗底色，打开/关闭后背景干净。

#include "mattebox_model_manager.h"

#include "../controls/action_button.h"
#include "../controls/status_badge.h"
#include "../pages/mattebox_param_card.h"
#include "../pages/mattebox_page_utils.h"
#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../theme/theme.h"

#include "../controls/task_progress.h"
#include "../controls/separator.h"
#include <QAction>
#include <QJsonArray>
#include <QJsonObject>
#include <QScrollBar>
#include <QSet>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <memory>

namespace {

// 一张功能卡里的一行模型：名字 + 大小一行，右边是下载按钮或已安装标，
// 下面是进度条 + 百分比/已下多少/速度。
struct ModelRow {
    QString id;
    QString module;
    QString file;
    double sizeMb = 0;  // 0 = 大小未知（以仓库页面为准）
    QLabel *nameLabel = nullptr;
    TaskProgress *bar = nullptr;
    QLabel *progressLabel = nullptr;
    ActionButton *downloadButton = nullptr;
    QAction *downloadAction = nullptr;
    StatusBadge *installedBadge = nullptr;
    bool installed = false;
    bool downloading = false;
    bool gated = false;
    bool hasUrl = false;
};

// 大小统一按十进制算（和桥的 size_mb 一致：字节数 / 1,000,000，
// 不是 MiB）：1GB 以上写“3.45GB”，以下写整数 MB（“141MB”，
// RVM mobilenetv3 的 15.5MB 写“16MB”）。
QString formatSizeBytes(double bytes) {
    if (bytes >= 1000000000.0) {
        return QStringLiteral("%1GB").arg(bytes / 1000000000.0, 0, 'f', 2);
    }
    return QStringLiteral("%1MB").arg(qRound(bytes / 1000000.0));
}

// 未开始下载时的进度行：总量已知写“等待下载 · 0MB/总量”，
// 总量未知写“等待下载 · 大小未知”。
QString waitingText(double sizeMb) {
    if (sizeMb > 0) {
        return QStringLiteral("等待下载 · 0MB/%1")
            .arg(formatSizeBytes(sizeMb * 1000000.0));
    }
    return QStringLiteral("等待下载 · 大小未知");
}

// 模型家族（桥从 models_catalog.py 的 family 字段发来）：
// 同一个家族是同一个做法的不同版本/大小，选一个下载就行，
// 不用全下。MatAnyone 1 和 2 是同一家族的两个版本，放一组；
// SAM3 和 SAM3.1 同理。分组只按目录顺序出现，不在 C++ 里硬编模型 id。
QString familyTitle(const QString &family) {
    static const QMap<QString, QString> titles = {
        {QStringLiteral("sam2.1"), QStringLiteral("SAM2.1")},
        {QStringLiteral("efficienttam"), QStringLiteral("EfficientTAM")},
        {QStringLiteral("sam3"), QStringLiteral("SAM3")},
        {QStringLiteral("matanyone"), QStringLiteral("MatAnyone")},
        {QStringLiteral("videomama"), QStringLiteral("VideoMaMa")},
        {QStringLiteral("rvm"), QStringLiteral("RVM")},
        {QStringLiteral("vitmatte"), QStringLiteral("ViTMatte")},
        {QStringLiteral("mematte"), QStringLiteral("MEMatte")},
        {QStringLiteral("birefnet"), QStringLiteral("BiRefNet")},
    };
    return titles.value(family, family);
}

QString familyTip() {
    return QStringLiteral(
        "同组的模型是同一类、同一个做法的不同版本/大小，"
        "选一个下载就行，装多了占地方。\n"
        "已经装了一个的话，其他的就不用下了；想换一个再下也行，"
        "不强制锁死。");
}

// 模型名太长（vitmatte-small-composition-1k 这种不断词的长串）
// 上一版用 ElidedLabel 截成 …，只剩一半名字。超过 26 个字就在
// 连字符/括号处断成两行显示全名，悬浮提示里也留全名。
QString wrapModelName(const QString &name) {
    if (name.size() <= 26) {
        return name;
    }
    // 先找中文括号（VideoMaMa（SammyLim/VideoMaMa）这种），
    // 再找 12 字以后的连字符，找不到就按 26 字硬断。
    const int paren = name.indexOf(QStringLiteral("（"));
    if (paren > 0) {
        return name.left(paren) + QStringLiteral("\n") + name.mid(paren);
    }
    int cut = -1;
    for (int i = qMin(name.size() - 1, 26); i >= 12; --i) {
        if (name.at(i) == QLatin1Char('-')) {
            cut = i + 1;
            break;
        }
    }
    if (cut < 0) {
        cut = 26;
    }
    return name.left(cut) + QStringLiteral("\n") + name.mid(cut);
}

}  // namespace

QWidget *buildModelManagerBody(MatteboxBridgeClient *bridge, QWidget *host) {
    auto *body = new QWidget;
    auto *layout = new QVBoxLayout(body);
    layout->setContentsMargins(Theme::dp(16), Theme::dp(16), Theme::dp(16), Theme::dp(16));
    // 开头不写“模型管理”四个字：弹窗标题栏已经是“模型管理”，再写
    // 一遍就是重复标题。参考图里上面只留这一行说明。
    auto *subtitle = new QLabel(QStringLiteral("每个功能一张卡片，点下载即可。"), body);
    subtitle->setWordWrap(true);
    subtitle->setToolTip(QStringLiteral(
        "先走国外直链（GitHub / Hugging Face 官方），不通自动换国内镜像。\n"
        "下完放在 models/<模块>/ 里；SAM3 要先在 Hugging Face 申请权限并登录。\n"
        "关了这个窗口，下载还在后台跑，不会断。"));
    layout->addWidget(subtitle);

    auto *status = new QLabel(QStringLiteral("正在读模型列表…"), body);
    status->setWordWrap(true);  // 状态文字长，窄窗口时换行，别被裁掉。

    // 三张功能卡并排（窄窗口时横向滚动，别把卡挤扁）。
    auto *scroll = new QScrollArea(body);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    // 卡片区内容多时滑条要让人看得见：模板滑条平时 2 秒就淡出藏起来，
    // 用户看不出下面还有内容，还以为最后一行被切掉了。这根滑条常驻
    // 显示（scrollPersistent，见 ScrollStyle），不用等悬停才出现。
    scroll->verticalScrollBar()->setProperty("scrollPersistent", true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // 黑方块修复（见文件头注释）：滚动区和视口都不填底。
    scroll->setAutoFillBackground(false);
    scroll->viewport()->setAutoFillBackground(false);
    auto *cardsBody = new QWidget(scroll);
    cardsBody->setAutoFillBackground(false);
    auto *cardsLayout = new QHBoxLayout(cardsBody);
    // 底部留白：滚到底最后一行下面还有 16px 空，不贴底边，
    // 不然最后一行看着像被弹窗底边切掉一半。
    cardsLayout->setContentsMargins(0, 0, 0, Theme::dp(16));
    cardsLayout->setSpacing(12);
    cardsLayout->setAlignment(Qt::AlignTop);
    struct CardSlot {
        QString module;
        QVBoxLayout *content = nullptr;
    };
    // 卡的顺序就是用的顺序：粗选 → 抠像 → 精修。
    QList<CardSlot> cards;
    const QList<QPair<QString, QString>> cardDefs = {
        {QStringLiteral("sam2"), QStringLiteral("粗选模型")},
        {QStringLiteral("matanyone2"), QStringLiteral("抠像模型")},
        {QStringLiteral("vitmatte"), QStringLiteral("精修模型")},
    };
    for (const auto &def : cardDefs) {
        QVBoxLayout *content = nullptr;
        auto *card = PageShared::makeParamCard(def.second, cardsBody, &content);
        // 卡最少 340 宽：3 张 + 间距 + 边距约 1090，弹窗内容区约 1226 宽放得下。
        card->setMinimumWidth(340);
        cardsLayout->addWidget(card, 1);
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
    // 点“下载”发出去、还没回包的请求：id → 模型 id。桥拒绝（比如
    // 网络不通）时回包里带错，这里按它把那行恢复成“下载”，别让
    // 按钮一直卡在“停止”上。
    auto startReqs = std::make_shared<QMap<int, QString>>();
    // “取消”按钮的排队：桥一次只等一个请求，多个取消要一个一个发。
    // 队首发出去、在等回包时 cancelReqId 是它的请求 id，-1 表示没在发。
    auto cancelQueue = std::make_shared<QStringList>();
    auto cancelReqId = std::make_shared<int>(-1);
    auto cancelModelId = std::make_shared<QString>();
    auto pumpCancelQueue = std::make_shared<std::function<void()>>();

    auto setRowDownloading = [rows](const QString &modelId, bool downloading) {
        auto it = rows->find(modelId);
        if (it == rows->end()) {
            return;
        }
        ModelRow &row = *it;
        row.downloading = downloading;
        if (row.downloadAction) {
            row.downloadAction->setText(downloading ? QStringLiteral("停止")
                                                    : QStringLiteral("下载"));
        }
        if (row.downloadButton) {
            row.downloadButton->setAppearance(
                downloading ? ActionButton::Appearance::Danger
                            : ActionButton::Appearance::Primary);
        }
    };
    auto resetRowToWaiting = [rows](const QString &modelId) {
        auto it = rows->find(modelId);
        if (it == rows->end()) {
            return;
        }
        ModelRow &row = *it;
        row.downloading = false;
        if (row.downloadAction) {
            row.downloadAction->setText(QStringLiteral("下载"));
        }
        if (row.downloadButton) {
            row.downloadButton->setAppearance(ActionButton::Appearance::Primary);
        }
        if (row.bar) {
            row.bar->setProgress(0, 100);
        }
        if (row.progressLabel) {
            row.progressLabel->setText(waitingText(row.sizeMb));
        }
    };

    *pumpCancelQueue = [bridge, rows, status, cancelQueue, cancelReqId,
                        cancelModelId, pumpCancelQueue, resetRowToWaiting] {
        if (*cancelReqId != -1 || cancelQueue->isEmpty()) {
            return;
        }
        const QString modelId = cancelQueue->takeFirst();
        QJsonObject params;
        params[QStringLiteral("window")] = QStringLiteral("模型管理");
        params[QStringLiteral("model_id")] = modelId;
        const int id = bridge->sendRequest(QStringLiteral("cancelDownload"), params);
        if (id == -1) {
            // 桥正忙（比如正在回模型列表）：放回队首，这次先不取消，
            // 状态栏明说，等用户再点一次“取消”。
            cancelQueue->prepend(modelId);
            status->setText(QStringLiteral("桥正忙，取消没发出去：等一下再点“取消”。"));
            return;
        }
        *cancelReqId = id;
        *cancelModelId = modelId;
        resetRowToWaiting(modelId);
    };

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
                             }
                             if (row.downloadButton) {
                                 row.downloadButton->setAppearance(
                                     ActionButton::Appearance::Primary);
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
                             if (row.downloadButton) {
                                 row.downloadButton->hide();
                             }
                             if (row.installedBadge) {
                                 row.installedBadge->show();
                             }
                             if (row.bar) {
                                 row.bar->setProgress(100, 100);
                             }
                             if (row.progressLabel) {
                                 row.progressLabel->setText(
                                     QStringLiteral("100% · 已安装") +
                                     (row.sizeMb > 0
                                         ? QStringLiteral(" · %1").arg(
                                               formatSizeBytes(row.sizeMb * 1000000.0))
                                         : QString()));
                             }
                             status->setText(QStringLiteral("下载完成：%1").arg(id));
                             return;
                         }
                         if (state == QStringLiteral("cancelled")) {
                             // 停下来的 .part 文件留着，下次点“下载”能断点续传。
                             row.downloading = false;
                             if (row.downloadAction) {
                                 row.downloadAction->setText(QStringLiteral("下载"));
                             }
                             if (row.downloadButton) {
                                 row.downloadButton->setAppearance(
                                     ActionButton::Appearance::Primary);
                             }
                             if (row.bar) {
                                 row.bar->setProgress(0, 100);
                             }
                             if (row.progressLabel) {
                                 row.progressLabel->setText(
                                     downloaded > 0
                                         ? QStringLiteral("已取消 · 已下 %1，下次断点续传")
                                               .arg(formatSizeBytes(downloaded))
                                         : waitingText(row.sizeMb));
                             }
                             status->setText(QStringLiteral("已取消下载：%1").arg(id));
                             return;
                         }
                         if (row.bar) {
                             if (total > 0) {
                                 row.bar->setProgress(qBound(0, percent, 100), 100);
                             } else {
                                 row.bar->setPendingText(
                                     QStringLiteral("已下 %1 · %2 MB/s")
                                         .arg(formatSizeBytes(downloaded)).arg(speed, 0, 'f', 1));
                                 row.bar->setProgress(0, 0);
                             }
                         }
                         if (row.progressLabel) {
                             if (total > 0) {
                                 row.progressLabel->setText(
                                     QStringLiteral("%1% · %2/%3 · %4 MB/s")
                                         .arg(percent)
                                         .arg(formatSizeBytes(downloaded))
                                         .arg(formatSizeBytes(total))
                                         .arg(speed, 0, 'f', 1));
                             } else {
                                 row.progressLabel->setText(
                                     QStringLiteral("已下 %1 · %2 MB/s")
                                         .arg(formatSizeBytes(downloaded))
                                         .arg(speed, 0, 'f', 1));
                             }
                         }
                     });

    QObject::connect(bridge, &MatteboxBridgeClient::requestFinished, body,
                     [bridge, body, cards, rows, status, reqId, dlReqId, startReqs,
                      cancelQueue, cancelReqId, cancelModelId, pumpCancelQueue,
                      resetRowToWaiting, setRowDownloading]
                     (int id, bool ok, const QJsonObject &payload) {
                         // “取消”队列：这一条停完了，发下一条。
                         if (id == *cancelReqId) {
                             *cancelReqId = -1;
                             if (!ok) {
                                 // 取消没发出去：那行还在下，把按钮恢复成“停止”，
                                 // 别让用户以为已经停了。
                                 setRowDownloading(*cancelModelId, true);
                                 status->setText(QStringLiteral("取消失败：%1")
                                                     .arg(PageShared::bridgeErrorText(payload)));
                                 MatteBoxErrorLog::recordError(
                                     QStringLiteral("model"), QStringLiteral("取消下载"),
                                     payload);
                             }
                             (*pumpCancelQueue)();
                             return;
                         }
                         // 点“下载”发出去、桥拒绝了（比如网络不通）：
                         // 把那行恢复成“下载”，别让按钮卡在“停止”上。
                         if (startReqs->contains(id)) {
                             const QString modelId = startReqs->take(id);
                             if (!ok) {
                                 resetRowToWaiting(modelId);
                                 status->setText(QStringLiteral("下载没开始：%1")
                                                     .arg(PageShared::bridgeErrorText(payload)));
                                 MatteBoxErrorLog::recordError(
                                     QStringLiteral("model"), QStringLiteral("下载模型"),
                                     payload);
                             }
                             return;
                         }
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
                                 if (row.downloadAction) {
                                     row.downloadAction->setText(QStringLiteral("停止"));
                                 }
                                 if (row.downloadButton) {
                                     row.downloadButton->setAppearance(
                                         ActionButton::Appearance::Danger);
                                 }
                                 if (row.bar) {
                                     if (total > 0) {
                                         row.bar->setProgress(percent, 100);
                                     } else {
                                         row.bar->setPendingText(
                                             QStringLiteral("已下 %1 · %2 MB/s")
                                                 .arg(formatSizeBytes(downloaded)).arg(speed, 0, 'f', 1));
                                         row.bar->setProgress(0, 0);
                                     }
                                 }
                                 if (row.progressLabel) {
                                     row.progressLabel->setText(
                                         total > 0
                                             ? QStringLiteral("%1% · %2/%3 · %4 MB/s")
                                                   .arg(percent)
                                                   .arg(formatSizeBytes(downloaded))
                                                   .arg(formatSizeBytes(total))
                                                   .arg(speed, 0, 'f', 1)
                                             : QStringLiteral("已下 %1 · %2 MB/s")
                                                   .arg(formatSizeBytes(downloaded))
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
                         // 大卡里再分子组：同一家族的模型放一个小组，
                         // 组标题写明“同组选一个就行”，别让用户以为全都要下。
                         // 小组按目录顺序第一次出现时建，组内顺序就是目录顺序。
                         // family → 小组里放模型行的布局。
                         // 哪些卡已经放过小组：同一张卡里第二个及以后
                         // 的家族小组前面，先放一条分割线（见下面）。
                         QSet<QVBoxLayout *> cardsWithGroup;
                         QMap<QString, QVBoxLayout *> groupBodies;
                         auto cardFor = [&cards](const QString &module) {
                             // 粗选卡：sam2（含 SAM3、EfficientTAM）；
                             // 抠像卡：matanyone2 + rvm；精修卡：vitmatte。
                             if (module == QStringLiteral("sam2")) {
                                 return cards.at(0).content;
                             }
                             if (module == QStringLiteral("matanyone2") ||
                                 module == QStringLiteral("rvm")) {
                                 return cards.at(1).content;
                             }
                             if (module == QStringLiteral("vitmatte")) {
                                 return cards.at(2).content;
                             }
                             return cards.last().content;  // 未知模块先放精修卡，不丢行
                         };
                         for (const QJsonValue &v : models) {
                             const QJsonObject m = v.toObject();
                             const QString modelId = m.value(QStringLiteral("id")).toString();
                             const QString name = m.value(QStringLiteral("name")).toString();
                             const QString module = m.value(QStringLiteral("module")).toString();
                             const QString family = m.value(QStringLiteral("family")).toString();
                             const QString file = m.value(QStringLiteral("file")).toString();
                             const QString remark = m.value(QStringLiteral("remark")).toString();
                             const QString license = m.value(QStringLiteral("license")).toString();
                             const bool installed = m.value(QStringLiteral("installed")).toBool();
                             const bool gated = m.value(QStringLiteral("gated")).toBool();
                             const bool hasUrl = !m.value(QStringLiteral("url")).toString().isEmpty();
                             const double sizeMb = m.value(QStringLiteral("size_mb")).toDouble();
                             // 模型介绍不堆在界面上：放进这行的悬浮提示里。
                             QString rowTip = remark;
                             rowTip += QStringLiteral("\n下载到 models/%1/ 里。").arg(module);
                             if (gated) {
                                 // 门控模型桥也下不了（do_download_model 直接
                                 // 拒绝）：别给能点的“下载”，只给手动下载的说明。
                                 rowTip += QStringLiteral(
                                     "\n门控模型，应用内下不了：先在 Hugging Face 申请权限，"
                                     "批了之后手动下载 %1，放到 models/%2/ 里。")
                                     .arg(file, module);
                             } else if (!hasUrl) {
                                 rowTip += QStringLiteral(
                                     "\n没有直接下载链接：手动下载 %1，放到 models/%2/ 里。")
                                     .arg(file, module);
                             }
                             if (!license.isEmpty()) {
                                 rowTip += QStringLiteral("\n协议：%1").arg(license);
                             }
                             auto *rowWidget = new QWidget;
                             rowWidget->setToolTip(rowTip);
                             auto *rowLayout = new QVBoxLayout(rowWidget);
                             rowLayout->setContentsMargins(0, 6, 0, 6);
                             rowLayout->setSpacing(2);
                             // 一行：名字 + 大小，右边是下载按钮或已安装标。
                             // 名字是长英文（vitmatte-small-composition-1k
                             // 这种不断词的长串）：上一版 ElidedLabel 截成 …，
                             // 只剩一半名字。现在用可换行的 QLabel + 手动断行
                             // 显示全名，悬浮提示里也留全名 + 介绍。
                             auto *topRow = new QHBoxLayout();
                             topRow->setContentsMargins(0, 0, 0, 0);
                             topRow->setSpacing(8);
                             auto *nameLabel = new QLabel(rowWidget);
                             nameLabel->setWordWrap(true);
                             // 名字一行只写名字，不拼大小：名字 + 大小拼一行
                             // 太长时，QLabel 在横向布局里换行后高度不跟着长，
                             // 第二行会被下面的进度条盖住（实测
                             // sam2.1_hiera_base_plus 的 324MB 就丢了）。
                             // 大小本来就在下面那行进度文字里
                             // （“等待下载 · 0MB/324MB”），已安装的也补在
                             // 进度文字里，这里不再拼。
                             nameLabel->setText(wrapModelName(name));
                             nameLabel->setToolTip(
                                 // 全名 + 介绍：名字再长，这里也看得到全名。
                                 name + QStringLiteral("\n") + rowTip);
                             topRow->addWidget(nameLabel, 1);
                             auto *badge = new StatusBadge(
                                 QStringLiteral("已安装"), StatusBadge::State::Online,
                                 rowWidget);
                             badge->setToolTip(
                                 QStringLiteral("这个模型已经装好了，不用重下。"));
                             badge->setVisible(installed);
                             topRow->addWidget(badge);
                             // 没装的才有按钮：能下的给蓝色“下载”，门控 /
                             // 没直链的给置灰“手动下载”（点不了，说明在提示里）。
                             QAction *downloadAction = nullptr;
                             ActionButton *downloadButton = nullptr;
                             if (!installed) {
                                 const bool canDownload = hasUrl && !gated;
                                 downloadAction = new QAction(
                                     canDownload ? QStringLiteral("下载")
                                                 : QStringLiteral("手动下载"),
                                     rowWidget);
                                 downloadAction->setToolTip(
                                     canDownload
                                         ? QStringLiteral("下载这个模型，可以同时下多个。")
                                         : gated
                                             ? QStringLiteral(
                                                   "门控模型，应用内下不了：先在 Hugging Face 申请权限，"
                                                   "批了之后手动下载 %1，放到 models/%2/ 里。")
                                                   .arg(file, module)
                                             : QStringLiteral(
                                                   "这个模型没有直接下载链接：手动下载 %1，"
                                                   "放到 models/%2/ 里。")
                                                   .arg(file, module));
                                 downloadAction->setEnabled(canDownload);
                                 downloadButton = new ActionButton(
                                     downloadAction, QString(), 0, rowWidget,
                                     canDownload ? ActionButton::Appearance::Primary
                                                 : ActionButton::Appearance::Plain,
                                     ActionButton::Density::Compact);
                                 topRow->addWidget(downloadButton);
                             }
                             rowLayout->addLayout(topRow);
                             auto *bar = new TaskProgress(rowWidget);
                             bar->setProgress(installed ? 100 : 0, 100);
                             bar->setToolTip(rowTip);
                             rowLayout->addWidget(bar);
                             auto *progressLabel = new QLabel(
                                 installed
                                     ? QStringLiteral("100% · 已安装") +
                                          (sizeMb > 0
                                              ? QStringLiteral(" · %1").arg(
                                                    formatSizeBytes(sizeMb * 1000000.0))
                                              : QString())
                                     : waitingText(sizeMb),
                                 rowWidget);
                             progressLabel->setToolTip(rowTip);
                             rowLayout->addWidget(progressLabel);
                             ModelRow row;
                             row.id = modelId;
                             row.module = module;
                             row.file = file;
                             row.sizeMb = sizeMb;
                             row.nameLabel = nameLabel;
                             row.bar = bar;
                             row.progressLabel = progressLabel;
                             row.downloadButton = downloadButton;
                             row.downloadAction = downloadAction;
                             row.installedBadge = badge;
                             row.installed = installed;
                             row.gated = gated;
                             row.hasUrl = hasUrl;
                             rows->insert(modelId, row);
                             if (downloadButton) {
                                 // 每行自己的下载按钮：点一下就下，再点一下是停止
                                 // （下了一半的 .part 文件留着，下次能断点续传）。
                                 // 关了弹窗下载还在后台跑：下载在桥进程里，不在界面里。
                                 QObject::connect(downloadButton, &ActionButton::clicked, body,
                                                  [bridge, rows, status, modelId, startReqs,
                                                   setRowDownloading] {
                                                      auto it = rows->find(modelId);
                                                      if (it == rows->end()) {
                                                          return;
                                                      }
                                                      ModelRow &row = *it;
                                                      if (row.downloading) {
                                                          QJsonObject params;
                                                          params[QStringLiteral("window")] =
                                                              QStringLiteral("模型管理");
                                                          params[QStringLiteral("model_id")] = modelId;
                                                          if (bridge->sendRequest(
                                                                  QStringLiteral("cancelDownload"),
                                                                  params) == -1) {
                                                              status->setText(
                                                                  QStringLiteral("停不下来：桥正忙，等一下再点。"));
                                                          } else {
                                                              setRowDownloading(modelId, false);
                                                              status->setText(
                                                                  QStringLiteral("正在停下载…"));
                                                          }
                                                          return;
                                                      }
                                                      if (row.installed) {
                                                          status->setText(
                                                              QStringLiteral("这个模型已经装好了，不用重下。"));
                                                          return;
                                                      }
                                                      QJsonObject params;
                                                      params[QStringLiteral("window")] =
                                                          QStringLiteral("模型管理");
                                                      params[QStringLiteral("model_id")] = modelId;
                                                      const int req = bridge->sendRequest(
                                                          QStringLiteral("downloadModel"), params);
                                                      if (req == -1) {
                                                          status->setText(
                                                              QStringLiteral("桥正忙，等一下再点下载。"));
                                                          return;
                                                      }
                                                      startReqs->insert(req, modelId);
                                                      setRowDownloading(modelId, true);
                                                      status->setText(
                                                          QStringLiteral("开始下载：%1").arg(modelId));
                                                  });
                             }
                             // 模型行放进自己家族的小组里：小组第一次出现时建，
                             // 组标题一行（家族名 + “同组选一个就行”），
                             // 下面是该组的模型行；小组之间留空，别挤在一起。
                             // 小组是视觉上的子分组，不是再套一层大卡片。
                             QVBoxLayout *groupBody = groupBodies.value(family, nullptr);
                             if (!groupBody) {
                                 // 不同家族之间加分割线（CC 2026-12-11 14:55）：
                                 // 同一张卡里已经有别的小组时，先放一条模板
                                 // Separator 细线（设置页同款强度 0.4，别太亮）
                                 // 再放新小组；同一家族内部的不同尺寸/版本
                                 // 之间不用分割线。
                                 auto *cardLayout = cardFor(module);
                                 if (cardsWithGroup.contains(cardLayout)) {
                                     auto *divider = new Separator(
                                         Qt::Horizontal, cardLayout->parentWidget());
                                     divider->setStrength(0.4);
                                     cardLayout->addWidget(divider);
                                 }
                                 cardsWithGroup.insert(cardLayout);
                                 auto *groupWidget = new QWidget;
                                 auto *groupLayout = new QVBoxLayout(groupWidget);
                                 groupLayout->setContentsMargins(0, 10, 0, 6);
                                 groupLayout->setSpacing(2);
                                 auto *header = new QLabel(
                                     QStringLiteral("%1 · 同组选一个就行")
                                         .arg(familyTitle(family)),
                                     groupWidget);
                                 header->setFont(Theme::font(13, QFont::DemiBold));
                                 header->setToolTip(familyTip());
                                 groupLayout->addWidget(header);
                                 groupBody = new QVBoxLayout;
                                 groupBody->setContentsMargins(0, 0, 0, 0);
                                 groupBody->setSpacing(2);
                                 groupLayout->addLayout(groupBody);
                                 groupBodies.insert(family, groupBody);
                                 cardLayout->addWidget(groupWidget);
                             }
                             groupBody->addWidget(rowWidget);
                         }
                         status->setText(QStringLiteral("共 %1 个模型。同组选一个下载就行，"
                                                        "不用全下；点每行自己的“下载”就下，"
                                                        "可以同时下多个；关了窗口下载还在后台跑。")
                                             .arg(models.size()));
                         // 行建好了，问一次进行中的下载状态：重开弹窗时
                         // 把后台还在下的进度补回来（见上面 dlReqId 分支）。
                         *dlReqId = bridge->sendRequest(QStringLiteral("getDownloadStatus"), {});
                     });

    // 底部三个按钮（参考图只有取消/关闭，导出日志是 CC 2026-12-10
    // 定过的“每个窗口都要有导出日志按钮”，2026-12-11 CC 说都要改，
    // 补上）：导出日志 = 只导这个窗口的出错日志，没有就提示、不导空文件；
    // 取消 = 取消全部正在下载的模型（已下完的不动，窗口不关）；
    // 关闭 = 关掉这个窗口，下载还在后台跑，不会断。
    // 底部：提示文字单独占一行（两行完整显示，不裁切），
    // 三个按钮单独放下一行右对齐。
    // 以前提示文字和两个按钮挤在同一行横向布局里，行高由按钮定，
    // 只够一行半，第二行“跑。”被切掉一半——CC 2026-12-11 截图指出。
    // status 还是同一块 QLabel（动态状态消息也写在这里），
    // 只是不再和按钮挤一行；文字内容不改。
    layout->addWidget(status);
    auto *bottomRow = new QHBoxLayout();
    bottomRow->addStretch(1);
    // 导出日志（CC 2026-12-10 定，2026-12-11 补上）：走各页同一个
    // 实现 PageShared::exportLogFor（只导这个窗口的出错日志，没有就
    // 在状态行提示“这个窗口没有出错日志”，不导空文件；文件名带窗口名
    // + 日期时间）。放在取消/关闭前面，三个按钮同一行右对齐。
    auto *exportLogButton = PageShared::makeButton(
        nullptr, QStringLiteral("导出日志"),
        QStringLiteral("导出这个窗口的出错日志（只导错的，成功的日志不导）。\n"
                       "这个窗口一条出错日志都没有时，会提示“这个窗口没有出错日志”，\n"
                       "不会导出空文件。文件名是“窗口名_错误日志_日期时间.log”。"),
        true, body);
    QObject::connect(exportLogButton, &ActionButton::clicked, body,
                     [body, status] {
                         PageShared::exportLogFor(QStringLiteral("model"), body, status);
                     });
    bottomRow->addWidget(exportLogButton);
    auto *cancelAllButton = PageShared::makeButton(
        nullptr, QStringLiteral("取消"),
        QStringLiteral("取消全部正在下载的模型（已下完的不动，窗口不关）。"),
        true, body);
    QObject::connect(cancelAllButton, &ActionButton::clicked, body,
                     [rows, status, cancelQueue, pumpCancelQueue] {
                         for (auto &row : *rows) {
                             if (row.downloading && !cancelQueue->contains(row.id)) {
                                 cancelQueue->append(row.id);
                             }
                         }
                         if (cancelQueue->isEmpty()) {
                             status->setText(QStringLiteral("没有正在下载的模型。"));
                             return;
                         }
                         status->setText(QStringLiteral("正在停下载…"));
                         (*pumpCancelQueue)();
                     });
    bottomRow->addWidget(cancelAllButton);
    auto *closeButton = PageShared::makeButton(
        nullptr, QStringLiteral("关闭"),
        QStringLiteral("关掉这个窗口，下载还在后台跑，不会断。"),
        true, body);
    QObject::connect(closeButton, &ActionButton::clicked, body, [body] {
        if (body->window()) {
            body->window()->close();
        }
    });
    bottomRow->addWidget(closeButton);
    layout->addLayout(bottomRow);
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
