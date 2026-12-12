// 节点参数面板实现。见 node_param_panel.h。

#include "node_param_panel.h"

#include "../controls/action_button.h"
#include "../controls/number_input.h"
#include "../controls/option_select.h"
#include "../controls/scale_slider.h"
#include "../controls/text_input.h"
#include "../pages/mattebox_model_select.h"
#include "../pages/mattebox_page_switch.h"
#include "../pages/mattebox_page_utils.h"
#include "../pages/mattebox_param_card.h"
#include "../theme/theme.h"

#include <QAction>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>
#include <cmath>

namespace mattebox::nodes {
namespace {

// 还没接通桥的参数：置灰+说明，不假装能调（和执行器不发它们对应）。
bool paramNotWired(const QString &key)
{
    static const QStringList keys = {
        QStringLiteral("non_overlap_masks"),
        QStringLiteral("track_direction"),
        QStringLiteral("memory_frames"),
        QStringLiteral("long_term_memory"),
        QStringLiteral("anchor_every_n_frames"),
        QStringLiteral("deflicker_radius"),
    };
    return keys.contains(key);
}

QString modelModuleFor(const QString &typeId)
{
    if (typeId == QStringLiteral("select"))
        return QStringLiteral("sam2");
    if (typeId == QStringLiteral("matte"))
        return QStringLiteral("matanyone2");
    if (typeId == QStringLiteral("refine"))
        return QStringLiteral("vitmatte");
    return QString();
}

} // namespace

NodeParamPanel::NodeParamPanel(GraphModel *model, QWidget *parent)
    : QWidget(parent), m_model(model)
{
    setFixedWidth(Theme::dp(300));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);
    m_scroll = new QScrollArea(this);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->viewport()->setAutoFillBackground(false);
    layout->addWidget(m_scroll, 1);
    rebuild();
}

void NodeParamPanel::showNode(const QString &nodeId)
{
    if (m_nodeId == nodeId && m_content)
        return;
    m_nodeId = nodeId;
    rebuild();
}

void NodeParamPanel::setModels(const QJsonArray &models)
{
    m_models = models;
    // 只在当前节点有模型下拉时重建（下载完立刻刷新，CC 规矩）。
    const NodeInstance *node = m_model ? m_model->node(m_nodeId) : nullptr;
    if (node && !modelModuleFor(node->typeId).isEmpty())
        rebuild();
}

void NodeParamPanel::setLocked(bool locked)
{
    m_locked = locked;
    if (m_content)
        m_content->setEnabled(!locked);
}

QString NodeParamPanel::statusText(const NodeInstance &node) const
{
    QString text;
    switch (node.state) {
    case NodeState::Idle:
        text = QStringLiteral("还没跑过：点节点上的开始，或下面「开始」。");
        break;
    case NodeState::Dirty:
        text = QStringLiteral("需要重跑（橙标）：参数/接线改过，"
                              "已有结果保留显示。");
        break;
    case NodeState::Running:
        text = QStringLiteral("正在跑…%1%")
                   .arg(qRound(node.progress));
        break;
    case NodeState::Paused:
        text = QStringLiteral("已暂停：点「继续」接着跑，或「取消」停掉。");
        break;
    case NodeState::Done:
        text = QStringLiteral("已算完（绿标）：查看器看这个节点的结果。");
        break;
    case NodeState::Failed:
        text = QStringLiteral("跑失败了（红标）：%1").arg(node.lastError);
        break;
    }
    if (node.passThrough)
        text += QStringLiteral("\n已禁用（Pass Through，Ctrl+P 启用）。");
    return text;
}

void NodeParamPanel::refreshStatus()
{
    const NodeInstance *node = m_model ? m_model->node(m_nodeId) : nullptr;
    if (node && m_statusLabel)
        m_statusLabel->setText(statusText(*node));
}

void NodeParamPanel::applyParam(const QString &key,
                                const QJsonValue &value)
{
    if (m_building || m_locked || m_nodeId.isEmpty())
        return;
    if (m_model->setParam(m_nodeId, key, value)) {
        emit paramEdited(m_nodeId);
        refreshStatus();
    }
}

void NodeParamPanel::rebuild()
{
    m_building = true;
    auto *content = new QWidget(m_scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, Theme::scrollTriggerWidth(), 0);
    layout->setSpacing(8);
    m_statusLabel = nullptr;

    const NodeInstance *node = m_model ? m_model->node(m_nodeId) : nullptr;
    if (!node || !node->type()) {
        auto *hint = PageShared::makeHintLabel(
            QStringLiteral("先在下面节点面板里选一个节点，"
                           "这里显示它的参数。\n"
                           "默认流程：导入素材 → 粗选跟踪 → 抠像 → "
                           "精修 → 导出，逐个点节点上的开始跑。"),
            content);
        layout->addWidget(hint);
        layout->addStretch();
        m_content = content;
        m_scroll->setWidget(content);
        m_building = false;
        return;
    }
    const NodeTypeDef *type = node->type();

    // ---- 头卡：节点名/类型/状态/输入口/开始暂停取消 ----
    QVBoxLayout *headCard = nullptr;
    auto *headBox = PageShared::makeParamCard(
        QStringLiteral("%1（%2）").arg(node->name, type->name), content,
        &headCard);
    headCard->addWidget(
        PageShared::makeHintLabel(type->description, content));
    m_statusLabel = new QLabel(statusText(*node), content);
    PageShared::styleHintLabel(m_statusLabel);
    headCard->addWidget(m_statusLabel);
    // 输入口清单：双输入节点一眼看清两路接没接、上游什么状态。
    QStringList inputLines;
    for (const PortDef &port : type->inputs) {
        QString line = QStringLiteral("· %1口：").arg(port.name);
        const Connection *found = nullptr;
        for (const Connection &conn : m_model->connections())
            if (conn.toNode == node->id && conn.toPort == port.id)
                found = &conn;
        if (!found) {
            line += port.optional ? QStringLiteral("没连（可选）")
                                  : QStringLiteral("没连（必填，先连线）");
        } else {
            const NodeInstance *from = m_model->node(found->fromNode);
            line += from ? QStringLiteral("接「%1」").arg(from->name)
                         : QStringLiteral("上游不见了");
        }
        inputLines.append(line);
    }
    if (!inputLines.isEmpty())
        headCard->addWidget(PageShared::makeHintLabel(
            inputLines.join(QLatin1Char('\n')), content));
    auto *buttonRow = new QHBoxLayout();
    buttonRow->setSpacing(6);
    const QString nodeId = node->id;
    auto addButton = [this, content, buttonRow, nodeId](
                         const QString &label, const QString &tip,
                         bool enabled, auto signal) {
        auto *action = new QAction(label, content);
        action->setToolTip(tip);
        auto *button = new ActionButton(action, QString(), 0, content);
        button->setEnabled(enabled);
        connect(button, &ActionButton::clicked, this,
                [this, nodeId, signal] { emit (this->*signal)(nodeId); });
        buttonRow->addWidget(button);
    };
    const bool running = node->state == NodeState::Running;
    const bool paused = node->state == NodeState::Paused;
    addButton(paused ? QStringLiteral("▶ 继续")
                     : QStringLiteral("▶ 开始"),
              QStringLiteral("只跑这个节点，不连带上游/下游。"
                             "上游没跑完会提示缺什么。"),
              !running && !node->passThrough,
              &NodeParamPanel::runRequested);
    addButton(QStringLiteral("❚❚ 暂停"),
              QStringLiteral("暂停正在跑的这个节点，点继续接着跑。"),
              running, &NodeParamPanel::pauseRequested);
    addButton(QStringLiteral("✕ 取消"),
              QStringLiteral("取消正在跑的这个节点，半成品不完整。"),
              running || paused, &NodeParamPanel::cancelRequested);
    headCard->addLayout(buttonRow);
    layout->addWidget(headBox);

    // ---- 参数卡：按 schema 分组 ----
    QStringList groups;
    for (const ParamDef &def : type->params)
        if (!groups.contains(def.group))
            groups.append(def.group);
    for (const QString &group : groups) {
        QVBoxLayout *card = nullptr;
        auto *box = PageShared::makeParamCard(group, content, &card);
        for (const ParamDef &def : type->params)
            if (def.group == group)
                buildParamControl(*node, def, card);
        layout->addWidget(box);
    }
    layout->addStretch();
    m_content = content;
    m_scroll->setWidget(content);
    content->setEnabled(!m_locked);
    m_building = false;
}

QWidget *NodeParamPanel::buildParamControl(const NodeInstance &node,
                                           const ParamDef &def,
                                           QVBoxLayout *card)
{
    const QJsonValue value = node.params.value(def.key);
    QString tooltip = def.tooltip;
    const bool notWired = paramNotWired(def.key);
    if (notWired)
        tooltip += QStringLiteral(
            "\n这个参数还没接通（Phase 2），现在置灰，调了也没用，"
            "所以不让调。");
    const QString nodeId = node.id;
    const QString key = def.key;
    QWidget *control = nullptr;

    // 模型下拉：只列已下载的，没装提示+打开模型管理。
    if (key == QStringLiteral("model")
        && !modelModuleFor(node.typeId).isEmpty()) {
        auto *combo = new OptionSelect(card->parentWidget());
        const QString current = value.toString();
        const int installed = PageShared::fillInstalledModels(
            combo, m_models, modelModuleFor(node.typeId), current);
        ActionButton *hintButton = nullptr;
        QWidget *hint =
            PageShared::makeModelHint(card->parentWidget(), &hintButton);
        connect(hintButton, &ActionButton::clicked, this,
                &NodeParamPanel::openModelManagerRequested);
        hint->setVisible(installed == 0);
        PageShared::makeFullWidthRow(card, def.label, combo, tooltip);
        card->addWidget(hint);
        if (installed > 0 && combo->findData(current) < 0) {
            combo->setCurrentIndex(-1);
            card->addWidget(PageShared::makeHintLabel(
                QStringLiteral("当前参数里的模型还没下载：去模型管理"
                               "下载，或在上面选一个已下载的。"),
                card->parentWidget()));
        }
        connect(combo, &QComboBox::currentIndexChanged, this,
                [this, combo, key](int index) {
                    if (index >= 0)
                        applyParam(key, combo->itemData(index).toString());
                });
        control = combo;
    } else if (def.type == ParamType::Bool) {
        auto *sw = new PageShared::Switch(card->parentWidget());
        sw->setChecked(value.toBool(def.defaultValue.toBool()));
        card->addLayout(PageShared::switchRow(def.label, sw, tooltip));
        connect(sw, &PageShared::Switch::toggled, this,
                [this, key](bool checked) { applyParam(key, checked); });
        control = sw;
    } else if (def.type == ParamType::Enum) {
        auto *combo = new OptionSelect(card->parentWidget());
        for (const auto &option : def.options)
            combo->addItem(option.second, option.first);
        const int index = combo->findData(value.toString());
        combo->setCurrentIndex(index >= 0 ? index : 0);
        PageShared::makeFullWidthRow(card, def.label, combo, tooltip);
        connect(combo, &QComboBox::currentIndexChanged, this,
                [this, combo, key, nodeId](int idx) {
                    if (idx < 0)
                        return;
                    const QString chosen = combo->itemData(idx).toString();
                    applyParam(key, chosen);
                    // 抠像预设：套成具体参数（和桥 PRESETS 一致），
                    // 套完每项还能再单改。
                    if (key == QStringLiteral("preset")) {
                        if (chosen == QStringLiteral("1080p_fast")) {
                            applyParam(QStringLiteral("max_size"), 720);
                            applyParam(QStringLiteral("warmup"), 5);
                        } else if (chosen
                                   == QStringLiteral("1080p_quality")) {
                            applyParam(QStringLiteral("max_size"), 1080);
                            applyParam(QStringLiteral("warmup"), 10);
                        } else if (chosen == QStringLiteral("4k_proxy")) {
                            applyParam(QStringLiteral("max_size"), 1280);
                            applyParam(QStringLiteral("warmup"), 10);
                        }
                        if (m_nodeId == nodeId)
                            rebuild();
                    }
                });
        control = combo;
    } else if (def.type == ParamType::Int
               && def.maxValue - def.minValue <= 10000) {
        ScaleSlider *slider = nullptr;
        card->addLayout(PageShared::makeSliderRow(
            def.label, int(def.minValue), int(def.maxValue),
            qMax(1, int(def.step)),
            value.toInt(def.defaultValue.toInt()), QString(), tooltip,
            &slider));
        connect(slider, &QSlider::valueChanged, this,
                [this, key](int v) { applyParam(key, v); });
        control = slider;
    } else if (def.type == ParamType::Int) {
        auto *spin = new NumberInput(card->parentWidget());
        spin->setRange(int(def.minValue), int(def.maxValue));
        spin->setValue(value.toInt(def.defaultValue.toInt()));
        if (def.minValue < 0)
            spin->setSpecialValueText(QStringLiteral("不限/到结尾"));
        card->addLayout(
            PageShared::labeledRow(def.label, spin, tooltip));
        connect(spin, &QSpinBox::valueChanged, this,
                [this, key](int v) { applyParam(key, v); });
        control = spin;
    } else if (def.type == ParamType::Double) {
        const double step = def.step > 0 ? def.step : 0.01;
        const int scale = qBound(1, int(std::round(1.0 / step)), 100000);
        ScaleSlider *slider = nullptr;
        const int decimals = step >= 1 ? 0 : (step >= 0.1 ? 1 : 2);
        card->addLayout(PageShared::makeSliderRow(
            def.label, int(std::round(def.minValue * scale)),
            int(std::round(def.maxValue * scale)), 1,
            int(std::round(value.toDouble(def.defaultValue.toDouble())
                           * scale)),
            QString(), tooltip, &slider, nullptr,
            [scale, decimals](int v) {
                return QString::number(v / double(scale), 'f', decimals);
            }));
        connect(slider, &QSlider::valueChanged, this,
                [this, key, scale](int v) {
                    applyParam(key, v / double(scale));
                });
        control = slider;
    } else if (def.type == ParamType::Path) {
        auto *edit = new TextInput(card->parentWidget());
        edit->setText(value.toString());
        edit->setPlaceholderText(
            key == QStringLiteral("out_dir")
                ? QStringLiteral("留空 = 节点自己的输出目录")
                : QStringLiteral("点下面按钮选，或把文件拖到查看器上"));
        PageShared::makeFullWidthRow(card, def.label, edit, tooltip);
        auto *row = new QHBoxLayout();
        row->setSpacing(6);
        auto addPick = [this, edit, key, row, card](
                           const QString &label, bool directory) {
            auto *action = new QAction(label, card->parentWidget());
            auto *button =
                new ActionButton(action, QString(), 0, card->parentWidget());
            connect(button, &ActionButton::clicked, this,
                    [this, edit, key, directory] {
                        const QString chosen =
                            directory
                                ? QFileDialog::getExistingDirectory(
                                      this, QStringLiteral("选择文件夹"),
                                      edit->text())
                                : QFileDialog::getOpenFileName(
                                      this, QStringLiteral("选择文件"),
                                      edit->text());
                        if (!chosen.isEmpty()) {
                            edit->setText(chosen);
                            applyParam(key, chosen);
                        }
                    });
            row->addWidget(button);
        };
        if (key == QStringLiteral("path")) {
            addPick(QStringLiteral("选视频文件"), false);
            addPick(QStringLiteral("选序列文件夹"), true);
        } else if (key == QStringLiteral("out_dir")) {
            addPick(QStringLiteral("选导出目录"), true);
        } else {
            addPick(QStringLiteral("选文件"), false);
        }
        row->addStretch();
        card->addLayout(row);
        connect(edit, &QLineEdit::editingFinished, this,
                [this, edit, key] { applyParam(key, edit->text()); });
        control = edit;
    } else if (def.type == ParamType::Json) {
        // 打点/框选在查看器上操作，这里只显示当前值；自定义原色
        // 允许手填 JSON（填错中文提示，不存坏值）。
        if (key == QStringLiteral("custom_primaries")) {
            auto *edit = new TextInput(card->parentWidget());
            edit->setText(value.isObject()
                              ? QString::fromUtf8(
                                    QJsonDocument(value.toObject())
                                        .toJson(QJsonDocument::Compact))
                              : QString());
            edit->setPlaceholderText(
                QStringLiteral("留空不用；填 {\"red\":[x,y],...}"));
            PageShared::makeFullWidthRow(card, def.label, edit, tooltip);
            connect(edit, &QLineEdit::editingFinished, this,
                    [this, edit, key] {
                        const QString text = edit->text().trimmed();
                        if (text.isEmpty()) {
                            applyParam(key, QJsonValue());
                            return;
                        }
                        QJsonParseError parseError;
                        const QJsonDocument doc = QJsonDocument::fromJson(
                            text.toUtf8(), &parseError);
                        if (parseError.error != QJsonParseError::NoError
                            || !doc.isObject()) {
                            emit statusMessage(
                                QStringLiteral(
                                    "自定义原色填错了：要 JSON 对象，"
                                    "如 {\"red\":[0.64,0.33],"
                                    "\"green\":[0.30,0.60],"
                                    "\"blue\":[0.15,0.06],"
                                    "\"white\":[0.3127,0.329]}。没保存。"),
                                true);
                            return;
                        }
                        applyParam(key, doc.object());
                    });
            control = edit;
        } else {
            QString summary;
            if (key == QStringLiteral("points")) {
                const QJsonArray points = value.toArray();
                const QJsonArray labels =
                    node.params.value(QStringLiteral("labels")).toArray();
                int fg = 0;
                for (const QJsonValue &label : labels)
                    if (label.toInt() == 1)
                        ++fg;
                summary = QStringLiteral(
                              "已打 %1 个点（前景 %2 / 背景 %3）。"
                              "选中这个节点，在查看器上点人打前景点，"
                              "右键打背景点。")
                              .arg(points.size())
                              .arg(fg)
                              .arg(points.size() - fg);
            } else if (key == QStringLiteral("labels")) {
                summary = QStringLiteral("点标签跟打点一起存，不用手填。");
            } else if (key == QStringLiteral("box")) {
                const QJsonArray box = value.toArray();
                summary = box.size() == 4
                              ? QStringLiteral("框选：(%1, %2) 到 (%3, %4)。"
                                               "查看器上拖框可改。")
                                    .arg(box.at(0).toInt())
                                    .arg(box.at(1).toInt())
                                    .arg(box.at(2).toInt())
                                    .arg(box.at(3).toInt())
                              : QStringLiteral("还没框选：选中这个节点，"
                                               "用框选工具在查看器上拖框。");
            } else {
                summary = tooltip;
            }
            auto *hint = PageShared::makeHintLabel(
                QStringLiteral("%1：%2").arg(def.label, summary),
                card->parentWidget());
            hint->setToolTip(tooltip);
            card->addWidget(hint);
            control = hint;
        }
    } else { // String
        auto *edit = new TextInput(card->parentWidget());
        edit->setText(value.toString(def.defaultValue.toString()));
        PageShared::makeFullWidthRow(card, def.label, edit, tooltip);
        connect(edit, &QLineEdit::editingFinished, this,
                [this, edit, key] { applyParam(key, edit->text()); });
        control = edit;
    }
    if (control && notWired)
        control->setEnabled(false);
    return control;
}

} // namespace mattebox::nodes
