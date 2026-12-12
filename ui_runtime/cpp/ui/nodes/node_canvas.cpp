// 节点画布主体：构造、模型绑定、视图变换、选择状态。
// 绘制/输入/操作/菜单在同目录其他文件（见 node_canvas.h 头注释）。
#include "node_canvas.h"

#include "node_geometry.h"

#include <QAction>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QSettings>
#include <algorithm>

namespace mattebox::nodes {
NodeCanvas::NodeCanvas(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(320, 200);
    m_clock = new QElapsedTimer;
    m_clock->start();
    m_ownedModel = new GraphModel(this);
    // 视图四开关持久化：先读上次的（QSettings），绑工程模型后以
    // 工程 settings 为准（setModel 覆盖）；改开关时两边都写。
    QSettings settings;
    GraphSettings graphSettings = m_ownedModel->settings();
    graphSettings.autoAlign =
        settings.value(QStringLiteral("nodeCanvas/autoAlign"), true).toBool();
    graphSettings.centerAlign =
        settings.value(QStringLiteral("nodeCanvas/centerAlign"), false)
            .toBool();
    graphSettings.straightLines =
        settings.value(QStringLiteral("nodeCanvas/straightLines"), false)
            .toBool();
    graphSettings.snapToGrid =
        settings.value(QStringLiteral("nodeCanvas/snapToGrid"), false)
            .toBool();
    m_ownedModel->setSettings(graphSettings);
    setModel(m_ownedModel);
    buildChrome();
}

NodeCanvas::~NodeCanvas() { delete m_clock; }

void NodeCanvas::setModel(GraphModel *model)
{
    if (m_model == model)
        return;
    if (m_model)
        disconnect(m_model, nullptr, this, nullptr);
    m_model = model;
    m_selection.clear();
    m_activeNodeId.clear();
    m_viewerNodeId.clear();
    m_selectedConnectionId.clear();
    m_selectedFrameId.clear();
    m_selectedWaypoint = {};
    cancelPlacement();
    if (m_model) {
        const GraphSettings &settings = m_model->settings();
        m_zoom = qBound<qreal>(0.1, settings.zoom, 4.0);
        m_pan = settings.pan;
        connect(m_model, &GraphModel::graphChanged, this, [this] {
            // 模型变了：清掉指向已删对象的选择，刷新绘制。
            QStringList kept;
            for (const QString &id : m_selection)
                if (m_model->node(id))
                    kept.append(id);
            if (kept != m_selection) {
                m_selection = kept;
                emit selectionChanged(m_selection);
            }
            if (!m_activeNodeId.isEmpty() && !m_model->node(m_activeNodeId))
                m_activeNodeId.clear();
            if (!m_selectedConnectionId.isEmpty()
                && !m_model->connection(m_selectedConnectionId))
                m_selectedConnectionId.clear();
            update();
        });
        connect(m_model, &GraphModel::nodeChanged, this,
                [this](const QString &) { update(); });
    }
    update();
}

void NodeCanvas::setSelectedNodes(const QStringList &nodeIds)
{
    QStringList kept;
    for (const QString &id : nodeIds)
        if (m_model && m_model->node(id) && !kept.contains(id))
            kept.append(id);
    setSelection(kept, kept.isEmpty() ? QString() : kept.last());
}

void NodeCanvas::setSelection(const QStringList &ids, const QString &active)
{
    const bool changed = ids != m_selection;
    m_selection = ids;
    const QString newActive =
        (!active.isEmpty() && ids.contains(active))
            ? active
            : (ids.isEmpty() ? QString() : ids.last());
    const bool activeChanged = newActive != m_activeNodeId;
    m_activeNodeId = newActive;
    if (changed)
        emit selectionChanged(m_selection);
    if (activeChanged) {
        emit activeNodeChanged(m_activeNodeId);
        if (!m_activeNodeId.isEmpty())
            emit paramsRefreshRequested(m_activeNodeId);
    }
    update();
}

void NodeCanvas::setViewerNodeId(const QString &nodeId)
{
    m_viewerNodeId = nodeId;
    update();
}

QPointF NodeCanvas::widgetToScene(const QPointF &widgetPos) const
{
    return (widgetPos - m_pan) / m_zoom;
}

QPointF NodeCanvas::sceneToWidget(const QPointF &scenePos) const
{
    return scenePos * m_zoom + m_pan;
}

void NodeCanvas::setZoomPercent(int percent, const QPointF &anchorWidget)
{
    const qreal newZoom = qBound<qreal>(0.1, percent / 100.0, 4.0);
    const QPointF anchor = anchorWidget.isNull()
        ? QPointF(width() / 2.0, height() / 2.0)
        : anchorWidget;
    const QPointF sceneAnchor = widgetToScene(anchor);
    m_zoom = newZoom;
    m_pan = anchor - sceneAnchor * m_zoom;
    if (m_zoomAction)
        m_zoomAction->setText(
            QStringLiteral("%1%").arg(qRound(m_zoom * 100)));
    applySettingsToModel();
    update();
}

void NodeCanvas::fitView()
{
    if (!m_model || m_model->nodes().isEmpty()) {
        m_zoom = 1.0;
        m_pan = {width() / 2.0, height() / 2.0};
        if (m_zoomAction)
            m_zoomAction->setText(QStringLiteral("100%"));
        applySettingsToModel();
        update();
        return;
    }
    QRectF bounds;
    for (const NodeInstance &node : m_model->nodes())
        bounds = bounds.isNull() ? geometry::nodeRect(node)
                                 : bounds.united(geometry::nodeRect(node));
    for (const FrameBox &frame : m_model->frames()) {
        const QRectF rect = geometry::frameRect(*m_model, frame);
        if (!rect.isNull())
            bounds = bounds.united(rect);
    }
    const qreal margin = 48;
    const qreal zoomX = (width() - margin * 2) / qMax<qreal>(1, bounds.width());
    const qreal zoomY =
        (height() - margin * 2) / qMax<qreal>(1, bounds.height());
    m_zoom = qBound<qreal>(0.1, qMin(zoomX, zoomY), 1.2);
    m_pan = QPointF(width() / 2.0, height() / 2.0) - bounds.center() * m_zoom;
    if (m_zoomAction)
        m_zoomAction->setText(
            QStringLiteral("%1%").arg(qRound(m_zoom * 100)));
    applySettingsToModel();
    update();
}

void NodeCanvas::setEditingLocked(bool locked)
{
    m_editingLocked = locked;
    if (locked)
        cancelPlacement();
    if (m_topBar)
        m_topBar->setEnabled(!locked);
}

void NodeCanvas::setChromeVisible(bool visible)
{
    m_chromeVisible = visible;
    if (m_topBar)
        m_topBar->setVisible(visible);
    if (m_viewCard)
        m_viewCard->setVisible(visible);
}

void NodeCanvas::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    syncChromeGeometry();
}

void NodeCanvas::syncChromeGeometry()
{
    if (m_topBar) {
        m_topBar->resize(m_topBar->sizeHint());
        m_topBar->move(10, 10);
        m_topBar->raise();
    }
    if (m_viewCard) {
        m_viewCard->resize(m_viewCard->sizeHint());
        m_viewCard->move(width() - m_viewCard->width() - 10, 10);
        m_viewCard->raise();
    }
}

void NodeCanvas::applySettingsToModel()
{
    if (!m_model)
        return;
    GraphSettings settings = m_model->settings();
    settings.zoom = m_zoom;
    settings.pan = m_pan;
    // setSettings 会发 graphChanged，画布监听里只刷新不回写，不成环。
    m_model->setSettings(settings);
}

} // namespace mattebox::nodes
