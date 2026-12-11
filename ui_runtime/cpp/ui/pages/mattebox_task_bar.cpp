// MatteBox：停止 + 导出日志任务栏实现。见 mattebox_task_bar.h。

#include "mattebox_task_bar.h"
#include "mattebox_page_utils.h"

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../controls/action_button.h"
#include "../controls/app_toast.h"

#include <QAction>
#include <QHBoxLayout>
#include <QLabel>

void MatteTaskBar::setStopVisible(bool visible) {
    if (m_stopButton) {
        m_stopButton->setVisible(visible);
    }
}

MatteTaskBar::MatteTaskBar(MatteboxBridgeClient *bridge, const QString &windowKey,
                           QLabel *statusLabel, QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_windowKey(windowKey),
      m_statusLabel(statusLabel) {
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    m_stopAction = new QAction(tr("停止"), this);
    m_stopAction->setToolTip(
        tr("停掉当前正在跑的任务：杀掉 runner，导航解开，能切页。\n"
           "之前写出的文件还在输出目录里，但不完整，不能当正式结果用；\n"
           "想继续就重新点开始跑一遍。"));
    m_stopAction->setEnabled(false);  // 没任务在跑时是禁用的
    m_stopButton = new ActionButton(m_stopAction, QString(), 0, this);
    layout->addWidget(m_stopButton);

    auto *exportAction = new QAction(tr("导出日志"), this);
    exportAction->setToolTip(
        tr("导出这个窗口的出错日志（只导错的，成功的日志不导）。\n"
           "这个窗口一条出错日志都没有时，会提示“这个窗口没有出错日志”，\n"
           "不会导出空文件。文件名是“窗口名_错误日志_日期时间.log”。"));
    m_exportLogButton = new ActionButton(exportAction, QString(), 0, this);
    layout->addWidget(m_exportLogButton);

    connect(m_stopButton, &ActionButton::clicked, this,
            &MatteTaskBar::onStopClicked);
    connect(m_exportLogButton, &ActionButton::clicked, this,
            &MatteTaskBar::onExportLogClicked);
    connect(m_bridge, &MatteboxBridgeClient::stopFinished, this,
            &MatteTaskBar::onStopFinished);
    connect(m_bridge, &MatteboxBridgeClient::taskRunningChanged, this,
            &MatteTaskBar::onTaskRunningChanged);
}

void MatteTaskBar::onTaskRunningChanged(bool running) {
    // 停止按钮只在任务跑着的时候亮：和左导航锁是同一个信号。
    // 正在停止时别把按钮又亮起来——onStopClicked 已经把它禁用了，
    // 这里只在 running 从 true 变 false（任务彻底结束）时恢复。
    // D-4：超时后 taskRunningChanged(false) 也会到这里，但桥里
    // 那个超时的旧任务还在跑（hasTimedOutTask），停止按钮不能变灰——
    // 以前直接禁用，超时后桥里还在跑的任务就再也停不掉了。
    if (running) {
        m_stopAction->setEnabled(true);
    } else if (m_stopAction->text() == tr("停止")) {
        m_stopAction->setEnabled(m_bridge->hasTimedOutTask());
    }
}

void MatteTaskBar::onStopClicked() {
    if (m_bridge->isStopInProgress()) {
        // R20：停止按钮连点——第 2 下开始已经在停了，以前显示
        // “没有正在跑的任务，不用停。”，是错的：任务还在停，
        // 只是还没停下来。讲清楚，别让用户以为任务没了、停止没点上。
        // （平时点过一次按钮就禁用了，这里是防键盘/重复事件钻进来。）
        if (m_statusLabel) {
            m_statusLabel->setText(tr("正在停止，请稍等…"));
        }
        return;
    }
    if (!m_bridge->stopCurrentTask()) {
        // 没任务在跑：按钮平时是禁用的，走到这里是误触。
        if (m_statusLabel) {
            m_statusLabel->setText(tr("没有正在跑的任务，不用停。"));
        }
        return;
    }
    // 点过一次就禁用，防连点发两遍 stopTask。
    m_stopAction->setText(tr("正在停止…"));
    m_stopAction->setEnabled(false);
    if (m_statusLabel) {
        m_statusLabel->setText(tr("正在停止，请稍等…"));
    }
}

void MatteTaskBar::onStopFinished(bool ok, const QJsonObject &payload) {
    m_stopAction->setText(tr("停止"));
    // 任务是不是还在跑，以桥的 taskRunning 为准：stop 回包时
    // TASK_STOPPED 已经先到了，锁已经解了，这里一般是 false。
    // D-4：停止超时（state=stopping）时桥里可能还有超时的旧任务
    // 在跑，按钮要留着能再点，别直接变灰。
    m_stopAction->setEnabled(m_bridge->isTaskRunning() ||
                             m_bridge->hasTimedOutTask());
    if (!m_statusLabel) {
        return;
    }
    const QString message = PageShared::displayText(
                    payload.value(QStringLiteral("message")).toString());
    if (ok) {
        // 桥的 stopTask 回包：message 已经是中文人话，带着半成品位置。
        m_statusLabel->setText(message.isEmpty() ? tr("已停止。")
                                                 : message);
    } else {
        // 15 秒超时 / 桥退了：导航已解开（客户端的 failsafe），
        // 这里只把原因写清楚，别假装停成功了。
        m_statusLabel->setText(message.isEmpty()
                                   ? tr("停止没确认：导航已解开，任务如果还在跑，等它自己跑完。")
                                   : message);
    }
}

void MatteTaskBar::onExportLogClicked() {
    const QString message =
        MatteBoxErrorLog::exportLog(m_windowKey, this);
    // 空字符串 = 用户在保存框里点了取消，状态不用改。
    if (!message.isEmpty() && m_statusLabel) {
        m_statusLabel->setText(message);
    }
}
