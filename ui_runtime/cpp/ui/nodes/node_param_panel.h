#pragma once

// 节点参数面板（节点化第三阶段）：选中哪个节点，右边就换成那个节点
// 的参数。控件全部由注册表 schema（node_types.h）驱动生成，复用
// 模板卡片/滑条/下拉/开关（mattebox_param_card），加新节点不用改
// 这里。模型下拉只列已下载的（mattebox_model_select），没装显示
// 提示+打开模型管理按钮；改参 → 图模型标脏（本节点+下游）并通知
// 主窗口标未保存。还没接通桥的参数（Phase 2）置灰并写清原因，
// 不做能调但没用的假参数。

#include "graph_model.h"

#include <QJsonArray>
#include <QWidget>

class QLabel;
class QScrollArea;
class QVBoxLayout;

namespace mattebox::nodes {

class NodeParamPanel final : public QWidget {
    Q_OBJECT
public:
    explicit NodeParamPanel(GraphModel *model, QWidget *parent = nullptr);

    // 显示某节点参数；空 id 显示「先选一个节点」。
    void showNode(const QString &nodeId);
    QString currentNodeId() const { return m_nodeId; }
    // 模型列表（桥 getModelStatus 的 models 数组）：主窗口读到/下载
    // 完装好时喂进来，模型下拉立刻刷新，不用重选节点。
    void setModels(const QJsonArray &models);
    // 运行中锁定参数（防结果和参数对不上）；状态行照常更新。
    void setLocked(bool locked);
    // 只刷状态行（运行进度/失败原因），不重建控件（跑着的时候用）。
    void refreshStatus();

signals:
    void paramEdited(const QString &nodeId); // 改参：主窗口标未保存
    void openModelManagerRequested();
    void runRequested(const QString &nodeId);
    void pauseRequested(const QString &nodeId);
    void cancelRequested(const QString &nodeId);
    void statusMessage(const QString &text, bool error);

private:
    void rebuild();
    QWidget *buildParamControl(const NodeInstance &node,
                               const ParamDef &def, QVBoxLayout *card);
    void applyParam(const QString &key, const QJsonValue &value);
    QString statusText(const NodeInstance &node) const;

    GraphModel *m_model = nullptr;
    QString m_nodeId;
    QJsonArray m_models;
    QScrollArea *m_scroll = nullptr;
    QWidget *m_content = nullptr;
    QLabel *m_statusLabel = nullptr;
    bool m_locked = false;
    bool m_building = false; // 建控件时设初值不触发改参
};

} // namespace mattebox::nodes
