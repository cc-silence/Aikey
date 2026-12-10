// MatteBox：每个抠像页工具栏里的“停止 + 导出日志”任务栏（CC 2026-12-10 决定）。
//
// 五个页（导入 / 粗选 / 抠像 / 精修 / 导出）的停止和导出日志逻辑是一样的，
// 别在每个页里复制一份：这里一个 widget 全包了，页里只加一行
//   toolbar->addWidget(new MatteTaskBar(m_bridge, "import", m_statusLabel, this));
// 停止按钮平时禁用，任务跑起来才亮（跟桥的 taskRunningChanged 走，
// 和左导航锁是同一个信号，不会各说各话）；导出日志按钮一直亮着，
// 随时能导出这个窗口的出错日志。
//
// 停止流程：点“停止”→ 调桥的 stopTask（插队发，不占 m_pendingId）→
// 桥杀 runner/ffmpeg、等工作线程收尾 → 先回 TASK_STOPPED（页面按失败
// 显示半成品信息），再回 stop 结果（这里显示“已停止：……”）。
// 15 秒没回也解开导航（客户端的 failsafe），不会永远锁死。

#pragma once

#include <QJsonObject>
#include <QWidget>

class MatteboxBridgeClient;
class QLabel;
class ActionButton;
class QAction;

class MatteTaskBar final : public QWidget {
    Q_OBJECT
public:
    // windowKey：窗口键名（import / select / matte / refine / export），
    // 导出日志按它分文件；statusLabel：显示“已停止：……”那行字的地方。
    explicit MatteTaskBar(MatteboxBridgeClient *bridge, const QString &windowKey,
                          QLabel *statusLabel, QWidget *parent = nullptr);
    // 抠像页的“取消”按钮（查看器顶栏）和这里的“停止”是同一个动作：
    // 顶栏点了取消就调它，和点工具栏的停止走同一条停止协议。
    void requestStop() { onStopClicked(); }
    // 抠像页把停止收进顶栏的“取消”按钮后，工具栏里只留“导出日志”：
    // 两个停止按钮摆在一起是重复的。别的页不动，停止还在这里。
    void setStopVisible(bool visible);

private slots:
    void onStopClicked();
    void onStopFinished(bool ok, const QJsonObject &payload);
    void onExportLogClicked();
    void onTaskRunningChanged(bool running);

private:
    MatteboxBridgeClient *m_bridge = nullptr;
    QString m_windowKey;
    QLabel *m_statusLabel = nullptr;
    QAction *m_stopAction = nullptr;
    ActionButton *m_stopButton = nullptr;
    ActionButton *m_exportLogButton = nullptr;
};
