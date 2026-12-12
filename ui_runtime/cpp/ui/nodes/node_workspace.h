#pragma once

// 节点工作区（节点化第三阶段主窗口整合）：一份壳 =
// 查看器（CompareViewer，含按节点换的竖工具栏）+ 节点面板
// （NodeCanvas，在查看器下方、时间线上方，分隔条调高度）+
// 时间线（TimelineBar，去掉开始主按钮）+ 右侧参数栏
// （NodeParamPanel，选中节点换参数）。执行走 NodeRunner。
// 主窗口只管菜单/工程文件/全屏/模板演示切换，节点业务都在这里。

#include "graph_model.h"
#include "node_runner.h"

#include <QJsonObject>
#include <QWidget>

class ActionButton;
class QLabel;
class MatteboxBridgeClient;
class QSplitter;

namespace PageShared {
class CompareViewer;
class TimelineBar;
}

namespace mattebox::nodes {

class NodeCanvas;
class NodeParamPanel;

class NodeWorkspace final : public QWidget {
    Q_OBJECT
public:
    explicit NodeWorkspace(MatteboxBridgeClient *bridge,
                           QWidget *parent = nullptr);

    GraphModel *model() { return &m_model; }
    NodeRunner *runner() { return m_runner; }
    NodeCanvas *canvas() { return m_canvas; }

    // 默认图：导入→粗选→抠像→精修→导出，双输入连好。
    void buildDefaultGraph();
    // 工程恢复：图 JSON + 查看器节点 + 时间线（fps/入/出）。
    bool loadProjectGraph(const QJsonObject &graph,
                          const QString &viewerNodeId,
                          const QJsonObject &timeline, QString *error);
    QJsonObject timelineJson() const;
    QString viewerNodeId() const { return m_viewerNodeId; }
    QString selectedNodeId() const { return m_selectedNodeId; }
    void selectNode(const QString &nodeId);
    void runSelectedNode();

    void setProjectBaseDir(const QString &dir);
    void refreshModels(const QJsonArray &models);

    // 面板显隐：全屏 = 参数面板+节点面板都藏，只留视频+时间线。
    void setFullscreen(bool fullscreen);
    bool isFullscreen() const { return m_fullscreen; }
    void setNodePanelVisible(bool visible);
    bool nodePanelVisible() const;
    void setParamPanelVisible(bool visible);
    bool paramPanelVisible() const;
    void focusCanvas();
    void focusTimeline();
    void focusParamPanel();
    // 导出日志的窗口键（按选中节点类型分，和执行器记日志一致）。
    QString exportLogWindowKey() const;
    void showStatus(const QString &text, bool error = false);

signals:
    void graphEdited();      // 改图/改参：主窗口标未保存+自动保存
    void statusMessage(const QString &text, bool error);
    void openModelManagerRequested();
    void fullscreenRequested(); // 查看器全屏按钮（F4 同一动作）

protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    // node_workspace.cpp：布局/选择/查看器显示
    void onSelectionChanged(const QStringList &nodeIds);
    void viewNode(const QString &nodeId);
    void refreshViewer();
    void refreshTimeline();
    void onFrameChanged(int frame);
    void positionFloatingBar();
    QStringList routeFiles(const NodeInstance &node,
                           const QString &route) const;
    QString upstreamFile(const NodeInstance &node, const QString &portId,
                         int frame) const;
    // node_workspace_tools.cpp：工具栏/查看器交互/快捷键
    void setupToolsForNode(const NodeInstance *node);
    // 任务运行中改图守卫：true = 已拦下并中文提示，调用方直接返回。
    // 画布/参数栏已锁定，查看器打点/框选/画笔/拖放/选素材走这里拦。
    bool guardRunning(const QString &action);
    void onToolActivated(const QString &id);
    void onToolChanged(const QString &id);
    void onPointClicked(const QPoint &pos, bool foreground);
    bool onMarqueeSelected(const QRect &rect); // false = 没存（守卫/零面积）
    void onTrimapChanged();
    void onFilesDropped(const QStringList &paths);
    void chooseMaterial(bool sequenceFolder);
    void installShortcuts();
    void setView(int index);
    void setChannel(int channel);

    GraphModel m_model;
    MatteboxBridgeClient *m_bridge = nullptr;
    NodeRunner *m_runner = nullptr;
    PageShared::CompareViewer *m_viewer = nullptr;
    PageShared::TimelineBar *m_timeline = nullptr;
    NodeCanvas *m_canvas = nullptr;
    NodeParamPanel *m_paramPanel = nullptr;
    QSplitter *m_splitter = nullptr;
    ActionButton *m_showPanelButton = nullptr; // 视频面板悬浮栏
    QLabel *m_statusLabel = nullptr;
    QString m_selectedNodeId;
    QString m_viewerNodeId;
    bool m_fullscreen = false;
    bool m_nodePanelWanted = true;  // 全屏前的节点面板显隐
    bool m_paramPanelWanted = true;
    int m_frame = 0;
};

} // namespace mattebox::nodes
