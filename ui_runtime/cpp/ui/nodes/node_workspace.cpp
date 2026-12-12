// 节点工作区实现（布局/选择/查看器）。见 node_workspace.h。

#include "node_workspace.h"

#include "node_canvas.h"
#include "node_param_panel.h"
#include "../controls/action_button.h"
#include "../pages/mattebox_compare_viewer.h"
#include "../pages/mattebox_page_utils.h"
#include "../pages/mattebox_param_card.h"
#include "../pages/mattebox_timeline_bar.h"
#include "../theme/theme.h"
#include "../../runtime/runtime_paths.h"

#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QMouseEvent>
#include <QPixmap>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSplitter>
#include <QSplitterHandle>
#include <QTimer>
#include <QVBoxLayout>

namespace mattebox::nodes {

NodeWorkspace::NodeWorkspace(MatteboxBridgeClient *bridge, QWidget *parent)
    : QWidget(parent), m_bridge(bridge)
{
    m_runner = new NodeRunner(&m_model, bridge, this);
    m_viewer = new PageShared::CompareViewer(this);
    m_viewer->setExportLogVisible(true);
    m_viewer->setPreviewSwitchVisible(true);
    m_canvas = new NodeCanvas(this);
    m_canvas->setModel(&m_model);
    m_canvas->setMinimumHeight(160);
    m_timeline = new PageShared::TimelineBar(this);
    // 时间线去掉开始主按钮：开始在每个节点上（悬浮小面板/参数栏）。
    m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryHidden);
    m_paramPanel = new NodeParamPanel(&m_model, this);
    m_statusLabel = new QLabel(QStringLiteral("就绪"), this);
    PageShared::styleHintLabel(m_statusLabel);

    // 中间：查看器 / 分隔条 / 节点面板 / 时间线 / 状态行。
    m_splitter = new QSplitter(Qt::Vertical, this);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->addWidget(m_viewer);
    m_splitter->addWidget(m_canvas);
    m_splitter->setStretchFactor(0, 3);
    m_splitter->setStretchFactor(1, 2);
    m_splitter->setSizes({620, 320});
    auto *centreWidget = new QWidget(this);
    auto *centre = new QVBoxLayout(centreWidget);
    centre->setContentsMargins(8, 8, 0, 8);
    centre->setSpacing(6);
    centre->addWidget(m_splitter, 1);
    centre->addWidget(m_timeline);
    centre->addWidget(m_statusLabel);
    // 右侧参数面板宽度可拖（CC 2026-12-12，和节点面板高度
    // 分隔条同款 QSplitter）：拖动查看器随之变宽/变窄，窗口
    // 缩放只动中间区（stretch 1/0），参数宽保持。上下限在
    // 参数面板自己身上（240–560dp），这里记住上次宽度。
    {
        auto settings = RuntimePaths::settings();
        m_paramWidth = qBound(
            Theme::dp(240),
            settings
                .value(QStringLiteral("nodeWorkspace/paramPanelWidth"),
                       Theme::dp(300))
                .toInt(),
            Theme::dp(560));
    }
    m_paramSplitter = new QSplitter(Qt::Horizontal, this);
    m_paramSplitter->setChildrenCollapsible(false);
    m_paramSplitter->addWidget(centreWidget);
    m_paramSplitter->addWidget(m_paramPanel);
    m_paramSplitter->setStretchFactor(0, 1);
    m_paramSplitter->setStretchFactor(1, 0);
    if (QSplitterHandle *handle = m_paramSplitter->handle(1)) {
        handle->setToolTip(QStringLiteral(
            "拖动调整参数面板宽度，双击恢复默认宽度。"));
        handle->installEventFilter(this);
    }
    connect(m_paramSplitter, &QSplitter::splitterMoved, this,
            [this](int, int) {
                if (m_paramPanel->isVisible()
                    && m_paramPanel->width() > 0) {
                    m_paramWidth = m_paramPanel->width();
                    saveParamWidth();
                }
                positionFloatingBar();
            });
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_paramSplitter, 1);

    // 视频面板小悬浮操作栏：节点面板藏起来时，左上角这颗按钮再打开。
    auto *showAction = new QAction(QStringLiteral("显示节点面板"), this);
    showAction->setToolTip(
        QStringLiteral("显示节点面板（F5）。节点面板右上角悬浮栏"
                       "的隐藏按钮可以再藏起来。"));
    m_showPanelButton = new ActionButton(showAction, QStringLiteral("chevron"),
                                         0, this,
                                         ActionButton::Appearance::Outline);
    m_showPanelButton->setVisible(false);
    connect(m_showPanelButton, &ActionButton::clicked, this, [this] {
        if (m_fullscreen)
            emit fullscreenRequested();
        setNodePanelVisible(true);
    });

    // ---- 画布信号 → 执行器/参数面板/查看器 ----
    connect(m_canvas, &NodeCanvas::selectionChanged, this,
            &NodeWorkspace::onSelectionChanged);
    // 多选时参数栏/查看器跟 active 节点（黄框主选中），不是
    // 选中列表第一个；active 在同一组选中里换也要刷新。
    connect(m_canvas, &NodeCanvas::activeNodeChanged, this,
            [this](const QString &nodeId) {
                if (!nodeId.isEmpty() && nodeId != m_selectedNodeId)
                    onSelectionChanged(
                        m_canvas->selectedNodes());
            });
    connect(m_canvas, &NodeCanvas::viewNodeRequested, this,
            &NodeWorkspace::viewNode);
    connect(m_canvas, &NodeCanvas::runNodeRequested, m_runner,
            &NodeRunner::runNode);
    connect(m_canvas, &NodeCanvas::pauseNodeRequested, m_runner,
            &NodeRunner::pauseNode);
    connect(m_canvas, &NodeCanvas::cancelNodeRequested, m_runner,
            &NodeRunner::cancelNode);
    connect(m_canvas, &NodeCanvas::graphEdited, this,
            &NodeWorkspace::graphEdited);
    connect(m_canvas, &NodeCanvas::hidePanelRequested, this,
            [this] { setNodePanelVisible(false); });
    connect(m_canvas, &NodeCanvas::statusMessage, this,
            [this](const QString &text) { showStatus(text); });
    connect(m_canvas, &NodeCanvas::paramsRefreshRequested, this,
            [this](const QString &nodeId) {
                if (nodeId == m_selectedNodeId)
                    m_paramPanel->showNode(nodeId);
            });
    // 被查看的节点被删/撤销没了、但选中没变时，上面选择信号不发：
    // 这里兜底清查看器+时间轴，不留残影。
    connect(&m_model, &GraphModel::graphChanged, this, [this] {
        if (!m_viewerNodeId.isEmpty() && !m_model.node(m_viewerNodeId)) {
            m_viewerNodeId.clear();
            m_canvas->setViewerNodeId(QString());
            m_frame = 0;
            refreshTimeline();
            refreshViewer();
        }
    });

    // ---- 参数面板 ----
    connect(m_paramPanel, &NodeParamPanel::paramEdited, this,
            [this](const QString &) {
                emit graphEdited();
                scheduleRefreshViewer(); // 拖滑条逐 tick 防抖
            });
    connect(m_paramPanel, &NodeParamPanel::openModelManagerRequested,
            this, &NodeWorkspace::openModelManagerRequested);
    connect(m_paramPanel, &NodeParamPanel::statusMessage, this,
            &NodeWorkspace::showStatus);

    // ---- 执行器 ----
    connect(m_runner, &NodeRunner::statusMessage, this,
            &NodeWorkspace::showStatus);
    connect(m_runner, &NodeRunner::runningChanged, this,
            [this](bool running) {
                // 任务中防改图冲突：画布锁编辑（还能暂停/取消/选中），
                // 参数栏锁参数（暂停/取消走节点小面板）。
                m_canvas->setEditingLocked(running);
                m_paramPanel->setLocked(running);
                m_timeline->setRangeLocked(running);
                m_paramPanel->refresh();
            });
    connect(m_runner, &NodeRunner::nodeRunFinished, this,
            [this](const QString &nodeId, bool ok) {
                Q_UNUSED(ok)
                // 任务结束重建面板保留滚动位置（refresh 内部保）。
                m_paramPanel->refresh();
                if (nodeId == m_viewerNodeId
                    || nodeId == m_selectedNodeId)
                    viewNode(nodeId);
                refreshTimeline();
                emit graphEdited(); // 结果状态变了，工程要存
            });

    // ---- 查看器/时间线 ----
    connect(m_viewer, &PageShared::CompareViewer::fullscreenClicked,
            this, &NodeWorkspace::fullscreenRequested);
    connect(m_timeline, &PageShared::TimelineBar::frameChanged, this,
            &NodeWorkspace::onFrameChanged);
    connect(m_timeline, &PageShared::TimelineBar::rangeChanged, this,
            [this](int inFrame, int outFrame) {
                // 时间线范围真生效：同步到全部导出节点的
                // in_frame/out_frame 参数 + 注入执行器（抠像
                // start/end、导出 in/out），tooltip 和实际一致。
                m_runner->setTimelineRange(inFrame, outFrame, true);
                bool exportShown = false;
                for (const NodeInstance &node : m_model.nodes()) {
                    if (node.typeId != QStringLiteral("export"))
                        continue;
                    m_model.setParam(node.id,
                                     QStringLiteral("in_frame"),
                                     inFrame);
                    m_model.setParam(node.id,
                                     QStringLiteral("out_frame"),
                                     outFrame);
                    if (node.id == m_selectedNodeId)
                        exportShown = true;
                }
                if (exportShown)
                    m_paramPanel->refresh();
                showStatus(QStringLiteral(
                               "渲染范围：第 %1 – %2 帧（抠像/导出"
                               "都按这个范围）")
                               .arg(inFrame)
                               .arg(outFrame));
                emit graphEdited();
            });
    connect(m_viewer, &PageShared::CompareViewer::viewChanged, this,
            [this](int) { refreshViewer(); });
    connect(m_viewer, &PageShared::CompareViewer::toolActivated, this,
            &NodeWorkspace::onToolActivated);
    connect(m_viewer, &PageShared::CompareViewer::currentToolChanged,
            this, &NodeWorkspace::onToolChanged);
    connect(m_viewer, &PageShared::CompareViewer::pointClicked, this,
            &NodeWorkspace::onPointClicked);
    connect(m_viewer, &PageShared::CompareViewer::marqueeSelected, this,
            &NodeWorkspace::onMarqueeSelected);
    connect(m_viewer, &PageShared::CompareViewer::trimapChanged, this,
            &NodeWorkspace::onTrimapChanged);
    connect(m_viewer, &PageShared::CompareViewer::fileDropped, this,
            &NodeWorkspace::onFilesDropped);
    connect(m_viewer, &PageShared::CompareViewer::exportLogClicked,
            this, [this] {
                PageShared::exportLogFor(exportLogWindowKey(), this,
                                         m_statusLabel);
            });
    connect(m_viewer,
            &PageShared::CompareViewer::eyedropperPicked, this,
            [this](const QColor &color, const QPoint &pos) {
                showStatus(
                    QStringLiteral("取色 (%1, %2)：RGB %3/%4/%5")
                        .arg(pos.x())
                        .arg(pos.y())
                        .arg(color.red())
                        .arg(color.green())
                        .arg(color.blue()));
            });
    connect(m_viewer, &PageShared::CompareViewer::lassoSelected, this,
            [this](const QPolygon &polygon) {
                // 套索转框选存进粗选节点（桥 sam2Track 只接点/框，
                // 不假装套索形状生效）。
                const QRect rect = polygon.boundingRect();
                if (!onMarqueeSelected(rect))
                    return; // 运行守卫/零面积已提示，不报假成功
                showStatus(
                    QStringLiteral("套索已按外接框存为框选（跟踪只接"
                                   "点/框）：(%1, %2) 到 (%3, %4)")
                        .arg(rect.left())
                        .arg(rect.top())
                        .arg(rect.right())
                        .arg(rect.bottom()));
            });

    installShortcuts();
    buildDefaultGraph();
}

void NodeWorkspace::buildDefaultGraph()
{
    m_model.clear();
    m_timeline->resetRange(); // 新工程不继承上个工程入/出点
    m_runner->setTimelineRange(0, -1, false);
    const QString loader = m_model.addNode(QStringLiteral("loader"),
                                           {20, 140});
    const QString select = m_model.addNode(QStringLiteral("select"),
                                           {300, 20});
    const QString matte = m_model.addNode(QStringLiteral("matte"),
                                          {580, 140});
    const QString refine = m_model.addNode(QStringLiteral("refine"),
                                           {860, 140});
    const QString exportNode =
        m_model.addNode(QStringLiteral("export"), {1140, 140});
    m_model.connectNodes(loader, QStringLiteral("image"), select,
                         QStringLiteral("image"));
    m_model.connectNodes(loader, QStringLiteral("image"), matte,
                         QStringLiteral("image"));
    m_model.connectNodes(select, QStringLiteral("mask"), matte,
                         QStringLiteral("mask"));
    m_model.connectNodes(loader, QStringLiteral("image"), refine,
                         QStringLiteral("image"));
    m_model.connectNodes(matte, QStringLiteral("alpha"), refine,
                         QStringLiteral("mask"));
    m_model.connectNodes(refine, QStringLiteral("fg"), exportNode,
                         QStringLiteral("fg"));
    m_model.connectNodes(refine, QStringLiteral("alpha"), exportNode,
                         QStringLiteral("alpha"));
    m_canvas->setModel(&m_model);
    selectNode(loader);
    m_canvas->fitView();
    showStatus(QStringLiteral(
        "默认流程已连好：导入素材 → 粗选跟踪 → 抠像 → 精修 → 导出。"
        "先选中导入节点选素材，点它上面的开始。"));
}

bool NodeWorkspace::loadProjectGraph(const QJsonObject &graph,
                                     const QString &viewerNodeId,
                                     const QJsonObject &timeline,
                                     QString *error)
{
    if (!m_model.fromJson(graph, error))
        return false;
    m_canvas->setModel(&m_model);
    m_projectFps = qBound(0.1,
                          timeline.value(QStringLiteral("fps"))
                              .toDouble(25),
                          240.0);
    const int inFrame =
        timeline.value(QStringLiteral("in_frame")).toInt(0);
    const int outFrame =
        timeline.value(QStringLiteral("out_frame")).toInt(-1);
    refreshTimeline();
    m_timeline->setRange(inFrame,
                         outFrame < 0 ? qMax(0, m_timeline->totalFrames() - 1)
                                      : outFrame);
    m_runner->setTimelineRange(m_timeline->inFrame(),
                               m_timeline->outFrame(), true);
    QString target = viewerNodeId;
    if (target.isEmpty() || !m_model.node(target)) {
        target = m_model.nodes().isEmpty()
                     ? QString()
                     : m_model.nodes().first().id;
    }
    selectNode(target);
    m_canvas->fitView();
    return true;
}

QJsonObject NodeWorkspace::timelineJson() const
{
    return QJsonObject{
        {QStringLiteral("fps"), m_timeline->fps()},
        {QStringLiteral("in_frame"), m_timeline->inFrame()},
        {QStringLiteral("out_frame"), m_timeline->outFrame()},
    };
}

void NodeWorkspace::selectNode(const QString &nodeId)
{
    m_canvas->setSelectedNodes(
        nodeId.isEmpty() ? QStringList() : QStringList{nodeId});
    onSelectionChanged(
        nodeId.isEmpty() ? QStringList() : QStringList{nodeId});
}

void NodeWorkspace::runSelectedNode()
{
    if (m_selectedNodeId.isEmpty()) {
        showStatus(QStringLiteral("先在节点面板里选一个节点，再运行。"),
                   true);
        return;
    }
    m_runner->runNode(m_selectedNodeId);
}

void NodeWorkspace::setProjectBaseDir(const QString &dir)
{
    m_runner->setProjectBaseDir(dir);
}

void NodeWorkspace::refreshModels(const QJsonArray &models)
{
    m_paramPanel->setModels(models);
}

void NodeWorkspace::showStatus(const QString &text, bool error)
{
    m_statusLabel->setText(text);
    emit statusMessage(text, error);
}

QString NodeWorkspace::exportLogWindowKey() const
{
    const NodeInstance *node = m_model.node(m_selectedNodeId);
    return node ? node->typeId : QStringLiteral("nodes");
}

// ---- 面板显隐 ----

bool NodeWorkspace::applyParamWidth()
{
    if (!m_paramSplitter || !m_paramPanel->isVisible()
        || m_paramSplitter->width() <= 0)
        return false;
    const int param = qBound(m_paramPanel->minimumWidth(), m_paramWidth,
                             m_paramPanel->maximumWidth());
    const int centre = qMax(0, m_paramSplitter->width() - param
                                   - m_paramSplitter->handleWidth());
    m_paramSplitter->setSizes({centre, param});
    return true;
}

void NodeWorkspace::saveParamWidth()
{
    auto settings = RuntimePaths::settings();
    settings.setValue(QStringLiteral("nodeWorkspace/paramPanelWidth"),
                      m_paramWidth);
}

bool NodeWorkspace::eventFilter(QObject *watched, QEvent *event)
{
    // 参数分隔条双击恢复默认 300dp（拖过头不用慢慢拖回来）。
    if (m_paramSplitter && watched == m_paramSplitter->handle(1)
        && event->type() == QEvent::MouseButtonDblClick) {
        m_paramWidth = Theme::dp(300);
        applyParamWidth();
        saveParamWidth();
        showStatus(QStringLiteral("参数面板宽度已恢复默认。"));
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void NodeWorkspace::setFullscreen(bool fullscreen)
{
    if (m_fullscreen == fullscreen)
        return;
    m_fullscreen = fullscreen;
    if (fullscreen) {
        m_nodePanelWanted = m_canvas->isVisible();
        m_paramPanelWanted = m_paramPanel->isVisible();
        if (m_paramPanel->isVisible() && m_paramPanel->width() > 0)
            m_paramWidth = m_paramPanel->width();
        m_canvas->setVisible(false);
        m_paramPanel->setVisible(false);
    } else {
        m_canvas->setVisible(m_nodePanelWanted);
        m_paramPanel->setVisible(m_paramPanelWanted);
        // 退出全屏参数面板回来时宽度还是进全屏前那个，分隔条
        // 随面板一起回来（面板藏着时 QSplitter 不画把手）。
        applyParamWidth();
    }
    m_viewer->setFullscreenState(fullscreen);
    positionFloatingBar();
    showStatus(fullscreen
                   ? QStringLiteral("全屏查看：参数面板和节点面板已隐藏，"
                                    "按 F4 或点左上角「显示节点面板」回来。")
                   : QStringLiteral("已退出全屏。"));
}

void NodeWorkspace::setNodePanelVisible(bool visible)
{
    if (m_fullscreen && visible) {
        // 全屏时点悬浮栏打开节点面板 = 先退出全屏。
        m_nodePanelWanted = true;
        emit fullscreenRequested();
        return;
    }
    m_nodePanelWanted = visible;
    m_canvas->setVisible(visible);
    positionFloatingBar();
}

bool NodeWorkspace::nodePanelVisible() const
{
    return m_canvas->isVisible();
}

void NodeWorkspace::setParamPanelVisible(bool visible)
{
    m_paramPanelWanted = visible;
    if (!m_fullscreen) {
        if (!visible && m_paramPanel->isVisible()
            && m_paramPanel->width() > 0)
            m_paramWidth = m_paramPanel->width();
        m_paramPanel->setVisible(visible);
        if (visible)
            applyParamWidth();
    }
}

bool NodeWorkspace::paramPanelVisible() const
{
    return m_paramPanel->isVisible();
}

void NodeWorkspace::focusCanvas()
{
    setNodePanelVisible(true);
    m_canvas->setFocus();
}

void NodeWorkspace::focusTimeline()
{
    m_timeline->setFocus();
}

void NodeWorkspace::focusParamPanel()
{
    setParamPanelVisible(true);
    m_paramPanel->focusFirstControl();
}

void NodeWorkspace::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (!m_paramWidthApplied && isVisible() && applyParamWidth())
        m_paramWidthApplied = true;
    positionFloatingBar();
}

void NodeWorkspace::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // 首次显示才知道总宽：按记住的宽度摆参数分隔条（构造时
    // 总宽为 0，setSizes 会被比例缩放挤坏）。
    if (!m_paramWidthApplied && applyParamWidth())
        m_paramWidthApplied = true;
    // 构造/resize 时画布还没显示，isVisible 是假的，悬浮按钮会
    // 误显示；真正显示后再按画布显隐定一次。
    positionFloatingBar();
}

void NodeWorkspace::positionFloatingBar()
{
    if (!m_showPanelButton)
        return;
    const bool show = !m_canvas->isVisible();
    m_showPanelButton->setVisible(show);
    if (show) {
        // 视频面板左上角小悬浮操作栏（查看器顶栏下面）。
        const QPoint topLeft = m_viewer->pos() + QPoint(12, 52);
        m_showPanelButton->move(topLeft);
        m_showPanelButton->raise();
    }
}

// ---- 选择 / 查看器 ----

void NodeWorkspace::onSelectionChanged(const QStringList &nodeIds)
{
    const QString active = m_canvas->activeNodeId();
    m_selectedNodeId = nodeIds.contains(active)
                           ? active
                           : (nodeIds.isEmpty() ? QString()
                                                : nodeIds.first());
    m_paramPanel->showNode(m_selectedNodeId);
    const NodeInstance *node = m_model.node(m_selectedNodeId);
    setupToolsForNode(node);
    if (!m_selectedNodeId.isEmpty()) {
        viewNode(m_selectedNodeId);
    } else {
        // 选中为空（删了被看的节点/点空白清选）：查看器和时间轴
        // 一起复位，别留着已删节点的画面和入出点。
        m_viewerNodeId.clear();
        m_canvas->setViewerNodeId(QString());
        m_frame = 0;
        refreshTimeline(); // 无节点：总帧 0、入出点复位
        refreshViewer();   // 空状态文案
    }
}

void NodeWorkspace::viewNode(const QString &nodeId)
{
    m_viewerNodeId = nodeId;
    m_canvas->setViewerNodeId(nodeId);
    refreshTimeline();
    refreshViewer();
}

QStringList NodeWorkspace::routeFiles(const NodeInstance &node,
                                      const QString &route) const
{
    QStringList files;
    const QJsonObject entry = node.outputs.value(route).toObject();
    for (const QJsonValue &value :
         entry.value(QStringLiteral("files")).toArray())
        files.append(value.toString());
    if (files.isEmpty() && route == QStringLiteral("image")) {
        // 导出节点 outputs 是 files 路（导出文件列表）。
        const QJsonObject filesEntry =
            node.outputs.value(QStringLiteral("files")).toObject();
        for (const QJsonValue &value :
             filesEntry.value(QStringLiteral("files")).toArray())
            files.append(value.toString());
    }
    return files;
}

QString NodeWorkspace::upstreamFile(const NodeInstance &node,
                                    const QString &portId, int frame) const
{
    for (const Connection &conn : m_model.connections()) {
        if (conn.toNode != node.id || conn.toPort != portId)
            continue;
        const NodeInstance *from = m_model.node(conn.fromNode);
        if (!from)
            return QString();
        const QStringList files = routeFiles(*from, conn.fromPort);
        if (files.isEmpty())
            return QString();
        return files.at(qBound(0, frame, files.size() - 1));
    }
    return QString();
}

void NodeWorkspace::refreshTimeline()
{
    const NodeInstance *node = m_model.node(m_viewerNodeId);
    int total = 0;
    QString frameDir;
    double fps = m_projectFps;
    if (node) {
        total = node->outputs.value(QStringLiteral("frame_count")).toInt();
        const QStringList image = routeFiles(*node, QStringLiteral("image"));
        if (!image.isEmpty())
            frameDir = QFileInfo(image.first()).absolutePath();
        if (node->typeId == QStringLiteral("loader"))
            fps = node->params.value(QStringLiteral("fps")).toDouble(25);
    }
    m_timeline->setFrames(total, frameDir, fps);
    m_timeline->setFrame(qBound(0, m_frame, qMax(0, total - 1)));
}

void NodeWorkspace::onFrameChanged(int frame)
{
    m_frame = frame;
    refreshViewer();
    // 切帧只是预览，不写 frame_idx/frame 参数（以前切帧就
    // 改参：工程莫名标未保存、打点归属还被悄悄改掉）。
    // 打点/框选/画笔时才把当前帧写进参数（见 tools）。
    // 跨帧看打点时状态栏提醒点属于哪一帧。
    const NodeInstance *node = m_model.node(m_selectedNodeId);
    if (node && node->typeId == QStringLiteral("select")
        && !node->params.value(QStringLiteral("points"))
                .toArray()
                .isEmpty()) {
        const int pointFrame =
            node->params.value(QStringLiteral("frame_idx")).toInt(0);
        if (pointFrame != frame && !m_timeline->isPlaying())
            showStatus(QStringLiteral(
                           "注意：已打的点在第 %1 帧，你现在看的是"
                           "第 %2 帧。在这帧打点会把打点帧改到"
                           "第 %2 帧。")
                           .arg(pointFrame)
                           .arg(frame));
    }
}

void NodeWorkspace::scheduleRefreshViewer()
{
    if (!m_refreshTimer) {
        m_refreshTimer = new QTimer(this);
        m_refreshTimer->setSingleShot(true);
        m_refreshTimer->setInterval(80);
        connect(m_refreshTimer, &QTimer::timeout, this,
                &NodeWorkspace::refreshViewer);
    }
    m_refreshTimer->start(); // 拖动中节流：停手 80ms 才重读图
}

void NodeWorkspace::refreshViewer()
{
    const NodeInstance *node = m_model.node(m_viewerNodeId);
    if (!node) {
        m_viewer->setSourceImage(QPixmap());
        m_viewer->setResultImage(QPixmap(), QString());
        m_viewer->setEmptyText(
            QStringLiteral("先在下面节点面板里选一个节点"));
        m_viewer->setFrameText(QString());
        return;
    }
    const int frame = m_timeline->frame();
    // A：上游素材（image/background 口）；B：本节点结果。
    QString aFile = upstreamFile(*node, QStringLiteral("image"), frame);
    if (aFile.isEmpty())
        aFile = upstreamFile(*node, QStringLiteral("background"), frame);
    if (aFile.isEmpty() && node->typeId == QStringLiteral("export"))
        aFile = upstreamFile(*node, QStringLiteral("fg"), frame);

    // B 按预览切换：0 原片（只看 A）/ 1 前景 / 2 Alpha / 3 合成。
    const int view = m_viewer->viewMode();
    QString bFile;
    QString bLabel;
    const auto pick = [this, node, frame](const QString &route,
                                          const QString &label,
                                          QString *file, QString *text) {
        const QStringList files = routeFiles(*node, route);
        if (!files.isEmpty()) {
            *file = files.at(qBound(0, frame, files.size() - 1));
            *text = label;
            return true;
        }
        return false;
    };
    if (view == 1) {
        if (!pick(QStringLiteral("fg"), QStringLiteral("前景"), &bFile,
                  &bLabel))
            pick(QStringLiteral("image"), QStringLiteral("图像"), &bFile,
                 &bLabel);
    } else if (view == 2) {
        if (!pick(QStringLiteral("alpha"), QStringLiteral("Alpha"),
                  &bFile, &bLabel))
            pick(QStringLiteral("mask"), QStringLiteral("蒙版"), &bFile,
                 &bLabel);
    } else if (view == 3 || view == 0) {
        // 合成/默认：本节点主输出。
        if (!pick(QStringLiteral("fg"), QStringLiteral("前景"), &bFile,
                  &bLabel)
            && !pick(QStringLiteral("image"), QStringLiteral("图像"),
                     &bFile, &bLabel)
            && !pick(QStringLiteral("mask"), QStringLiteral("蒙版"),
                     &bFile, &bLabel))
            pick(QStringLiteral("alpha"), QStringLiteral("Alpha"), &bFile,
                 &bLabel);
    }
    const auto loadCached = [this](const QString &file) {
        if (file.isEmpty())
            return QPixmap();
        const QFileInfo info(file);
        const QString key = file + QLatin1Char('|')
            + QString::number(info.size()) + QLatin1Char('|')
            + QString::number(
                  info.lastModified().toMSecsSinceEpoch());
        const auto it = m_pixmapCache.constFind(key);
        if (it != m_pixmapCache.constEnd())
            return it.value();
        QPixmap pixmap(file);
        if (m_pixmapCache.size() > 32)
            m_pixmapCache.clear();
        m_pixmapCache.insert(key, pixmap);
        return pixmap;
    };
    QPixmap aPix = loadCached(aFile);
    const QPixmap bPix = loadCached(bFile);
    // 导入节点没有上游：原片就是它自己的结果，A/B 都给它，
    // 不然查看器拿不到源图尺寸，画面一片黑（全屏实测）。
    if (aPix.isNull() && !bPix.isNull())
        aPix = bPix;
    m_viewer->setSourceImage(aPix);
    m_viewer->setResultImage(bPix, bLabel);
    const QSize imageSize = !aPix.isNull() ? aPix.size() : bPix.size();
    m_viewer->setImageSize(imageSize);
    if (aPix.isNull() && bPix.isNull()) {
        // 分清“真没跑”和“跑完了但当前预览路没图”：导入节点切
        // Alpha 时它没有 Alpha 输出，不能误报还没跑。
        if (node->hasResult() && view == 2) {
            m_viewer->setEmptyText(
                QStringLiteral("「%1」已跑完，但它没有 Alpha/蒙版"
                               "输出。切到原片或前景看结果。")
                    .arg(node->name));
        } else if (node->hasResult()) {
            m_viewer->setEmptyText(
                QStringLiteral("「%1」已跑完，但当前预览这一路没有"
                               "图。换个预览（原片/前景/Alpha）看。")
                    .arg(node->name));
        } else {
            m_viewer->setEmptyText(
                node->typeId == QStringLiteral("loader")
                    ? QStringLiteral("「%1」还没跑：右边选素材文件，"
                                     "点节点上的开始导入。")
                          .arg(node->name)
                    : QStringLiteral("「%1」还没跑过：先跑上游，再点"
                                     "这个节点上的开始。")
                          .arg(node->name));
        }
    } else {
        m_viewer->setEmptyText(QString()); // 有图就清旧空状态文案
    }
    m_viewer->setFrameText(
        QStringLiteral("%1 · 第 %2 帧").arg(node->name).arg(frame));
    // 粗选打点显示。
    if (node->typeId == QStringLiteral("select")) {
        QList<QPoint> fgPoints;
        QList<QPoint> bgPoints;
        const QJsonArray points =
            node->params.value(QStringLiteral("points")).toArray();
        const QJsonArray labels =
            node->params.value(QStringLiteral("labels")).toArray();
        for (int i = 0; i < points.size(); ++i) {
            const QJsonArray pair = points.at(i).toArray();
            if (pair.size() != 2)
                continue;
            const QPoint point(pair.at(0).toInt(), pair.at(1).toInt());
            if (i < labels.size() && labels.at(i).toInt() == 0)
                bgPoints.append(point);
            else
                fgPoints.append(point);
        }
        m_viewer->setPoints(fgPoints, bgPoints);
        m_viewer->setClickable(true);
    } else {
        m_viewer->setPoints({}, {});
        m_viewer->setClickable(node->typeId == QStringLiteral("refine")
                               || node->typeId == QStringLiteral("matte"));
    }
    // 精修/抠像 trimap 画笔覆盖层：按帧读回（抠像读下游精修
    // 目录，和存笔位置一致，不然画了切回来不见）。
    const QString trimapNode = trimapNodeIdFor(*node);
    if (!trimapNode.isEmpty()) {
        const QString overlay =
            QDir(m_runner->nodeOutDir(trimapNode))
                .filePath(QStringLiteral("trimap/%1").arg(
                    PageShared::frameFileName(
                        QStringLiteral("trimap_overlay_%04d.png"),
                        frame)));
        m_viewer->setTrimapOverlay(PageShared::loadTrimapOverlay(overlay));
    } else {
        m_viewer->setTrimapOverlay(QImage());
    }
}

QString NodeWorkspace::trimapNodeIdFor(const NodeInstance &node) const
{
    if (node.typeId == QStringLiteral("refine"))
        return node.id;
    if (node.typeId != QStringLiteral("matte"))
        return QString();
    for (const Connection &conn : m_model.connections()) {
        if (conn.fromNode != node.id)
            continue;
        const NodeInstance *to = m_model.node(conn.toNode);
        if (to && to->typeId == QStringLiteral("refine"))
            return to->id;
    }
    return QString();
}

} // namespace mattebox::nodes
