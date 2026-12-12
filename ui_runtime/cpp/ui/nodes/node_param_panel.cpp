// 节点参数面板实现。见 node_param_panel.h。

#include "node_param_panel.h"

#include "../controls/action_button.h"
#include "../controls/number_input.h"
#include "../controls/option_select.h"
#include "../controls/scale_slider.h"
#include "../controls/segmented_control.h"
#include "../controls/text_input.h"
#include "../pages/mattebox_model_select.h"
#include "../pages/mattebox_number_drag.h"
#include "../pages/mattebox_page_switch.h"
#include "../pages/mattebox_page_utils.h"
#include "../pages/mattebox_param_card.h"
#include "../theme/theme.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAction>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTimer>
#include <QWheelEvent>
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
    if (typeId == QStringLiteral("corridorkey"))
        return QStringLiteral("corridorkey");
    if (typeId == QStringLiteral("refine"))
        return QStringLiteral("vitmatte");
    return QString();
}

// 自定义原色统一口径：桥只要 8 数数组
// [红x,红y,绿x,绿y,蓝x,蓝y,白x,白y]。面板两种填法都接受
// （8 数数组，或 {"red":[x,y],"green":...,"blue":...,
// "white":...} 对象），归一成 8 数数组存，显示也显示数组。
bool parsePrimaries(const QString &text, QJsonArray *out)
{
    QJsonParseError parseError;
    const QJsonDocument doc =
        QJsonDocument::fromJson(text.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError)
        return false;
    QJsonArray numbers;
    if (doc.isArray()) {
        numbers = doc.array();
    } else if (doc.isObject()) {
        const QJsonObject obj = doc.object();
        for (const char *key : {"red", "green", "blue", "white"}) {
            const QJsonArray pair =
                obj.value(QString::fromLatin1(key)).toArray();
            if (pair.size() != 2)
                return false;
            numbers.append(pair.at(0));
            numbers.append(pair.at(1));
        }
    } else {
        return false;
    }
    if (numbers.size() != 8)
        return false;
    for (const QJsonValue &value : numbers) {
        if (!value.isDouble() || !std::isfinite(value.toDouble()))
            return false;
    }
    *out = numbers;
    return true;
}

QString primariesText(const QJsonValue &value)
{
    // 存量对象格式也显示成 8 数数组（和桥口径一致）。
    QJsonArray numbers;
    if (value.isArray()) {
        numbers = value.toArray();
    } else if (value.isObject()) {
        const QJsonObject obj = value.toObject();
        for (const char *key : {"red", "green", "blue", "white"}) {
            const QJsonArray pair =
                obj.value(QString::fromLatin1(key)).toArray();
            if (pair.size() != 2)
                return QString();
            numbers.append(pair.at(0));
            numbers.append(pair.at(1));
        }
    } else {
        return QString();
    }
    if (numbers.size() != 8)
        return QString();
    return QString::fromUtf8(
        QJsonDocument(numbers).toJson(QJsonDocument::Compact));
}

// 数值显示钳制：极值（fps=1e308）先钳 double 再转 int，
// 不溢出。模型层 setParam/fromJson 已钳，这里是显示保险。
double clampedValue(const ParamDef &def, const QJsonValue &value)
{
    double number = value.toDouble(def.defaultValue.toDouble());
    if (std::isnan(number))
        number = def.defaultValue.toDouble();
    return qBound(def.minValue, number, def.maxValue);
}

} // namespace

NodeParamPanel::NodeParamPanel(GraphModel *model, QWidget *parent)
    : QWidget(parent), m_model(model)
{
    // 宽度由工作区横向分隔条拖（CC 2026-12-12，和节点面板
    // 高度分隔条一样）：这里只定上下限——最窄 240dp 页签/滑条
    // 还能用，最宽 560dp 不把查看器挤没。默认 300dp 在工作区。
    setMinimumWidth(Theme::dp(240));
    setMaximumWidth(Theme::dp(560));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);
    // 页签栏在滚动区上方固定，滚参数时页签不动（Fusion 式）。
    // rebuild 时按节点类型重建/隐藏。
    m_tabs = new SegmentedControl({}, this);
    m_tabs->hide();
    layout->addWidget(m_tabs, 0, Qt::AlignHCenter);
    connect(m_tabs, &SegmentedControl::activated, this,
            [this](int index) {
                if (!m_tabTypeId.isEmpty())
                    m_tabByType.insert(m_tabTypeId, index);
                rebuild();
            });
    m_scroll = new QScrollArea(this);
    m_scroll->setFocusPolicy(Qt::NoFocus); // 不占 Tab 停靠，见 focusFirstControl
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
    if (models == m_models)
        return; // 模型列表没变不重建面板（任务结束常喂同一份）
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
    if (m_tabs)
        m_tabs->setEnabled(!locked); // 页签也纳入运行锁定
}

void NodeParamPanel::refresh()
{
    rebuild();
}

void NodeParamPanel::focusFirstControl()
{
    // 页签可见时先落页签（切页是面板第一层操作），否则第一个
    // 可见可用的参数控件。按视觉顺序找：页签在滚动区上方。
    if (m_tabs && m_tabs->isVisible() && m_tabs->isEnabled()) {
        for (QWidget *child : m_tabs->findChildren<QWidget *>())
            if (child->isVisible() && child->isEnabled()
                && (child->focusPolicy() & Qt::TabFocus)) {
                child->setFocus(Qt::TabFocusReason);
                return;
            }
    }
    if (m_content) {
        for (QWidget *child : m_content->findChildren<QWidget *>())
            if (child->isVisible() && child->isEnabled()
                && (child->focusPolicy() & Qt::TabFocus)) {
                child->setFocus(Qt::TabFocusReason);
                return;
            }
    }
    setFocus(Qt::TabFocusReason);
}

bool NodeParamPanel::eventFilter(QObject *watched, QEvent *event)
{
    // 面板内滑条/下拉/数值框劫持滚轮改值是审计实测问题：
    // 在面板层把滚轮转发给滚动区（不改模板控件本身行为，
    // 面板外照旧）。下拉已展开时滚轮归下拉列表，不拦。
    if (event->type() == QEvent::Wheel && m_scroll) {
        auto *widget = qobject_cast<QWidget *>(watched);
        for (QWidget *w = widget; w && w != this; w = w->parentWidget()) {
            if (qobject_cast<QAbstractItemView *>(w))
                break; // 下拉展开列表里，滚列表
            if (qobject_cast<ScaleSlider *>(w)
                || dynamic_cast<OptionSelect *>(w)
                || dynamic_cast<NumberInput *>(w)) {
                auto *wheel = static_cast<QWheelEvent *>(event);
                QScrollBar *bar = m_scroll->verticalScrollBar();
                const int delta = wheel->angleDelta().y();
                if (bar && delta != 0)
                    bar->setValue(bar->value() - delta / 2);
                wheel->accept();
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void NodeParamPanel::applyParam(const QString &key,
                                const QJsonValue &value)
{
    if (m_building || m_locked || m_nodeId.isEmpty())
        return;
    applyParamTo(m_nodeId, key, value);
}

void NodeParamPanel::applyParamTo(const QString &nodeId,
                                  const QString &key,
                                  const QJsonValue &value)
{
    if (m_building || m_locked || nodeId.isEmpty())
        return;
    if (m_model->setParam(nodeId, key, value))
        emit paramEdited(nodeId);
}

void NodeParamPanel::rebuild()
{
    // 同一节点重建（任务结束/套预设/切页签）保留滚动位置，
    // 不跳回顶部；换节点才从头看。
    const int savedScroll =
        m_lastBuiltNodeId == m_nodeId && m_scroll
                && m_scroll->verticalScrollBar()
            ? m_scroll->verticalScrollBar()->value()
            : 0;
    m_lastBuiltNodeId = m_nodeId;
    m_building = true;
    auto *content = new QWidget(m_scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, Theme::scrollTriggerWidth(), 0);
    layout->setSpacing(8);

    const NodeInstance *node = m_model ? m_model->node(m_nodeId) : nullptr;
    if (!node || !node->type()) {
        m_tabs->hide();
        m_tabTypeId.clear();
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

    // 参数栏直接从参数开始：节点信息卡整体去掉（CC 2026-12-12），
    // 节点名/状态在节点本身上看（绿/橙/红标），开始/暂停/取消在
    // 节点悬浮小面板，参数栏不重复放。

    // ---- 参数页签：参数多的节点顶部横向导航（Fusion 式）----
    // 页签控件标签构造时定死，换节点类型就重建一个；同类型切页
    // 只 rebuild 内容。记住每种节点停在哪页。
    int tabIndex = 0;
    if (type->tabs.isEmpty()) {
        m_tabs->hide();
        m_tabTypeId.clear();
    } else {
        if (m_tabTypeId != type->id) {
            QStringList labels;
            for (const ParamTabDef &tab : type->tabs)
                labels.append(tab.name);
            auto *tabs = new SegmentedControl(labels, this);
            // 页签行适配面板宽：SegmentedControl 默认按内容定宽
            // （SetMinAndMaxSize），调色六页签总宽超过面板时居中
            // 溢出、最后一个“范围”被右缘裁掉（审计实测）。改成
            // 通栏均分：按钮弹性宽度平分面板宽，页签多时字号
            // 收一档，六个页签全可见。
            if (tabs->layout())
                tabs->layout()->setSizeConstraint(
                    QLayout::SetDefaultConstraint);
            tabs->setSizePolicy(QSizePolicy::Expanding,
                                QSizePolicy::Fixed);
            for (QAbstractButton *child :
                 tabs->findChildren<QAbstractButton *>()) {
                auto *button = dynamic_cast<ActionButton *>(child);
                if (!button)
                    continue;
                button->setFlexibleWidth(true);
                button->setMinimumWidth(0);
                if (labels.size() >= 5)
                    button->setProperty("labelPixels", 12);
            }
            auto *panelLayout =
                qobject_cast<QVBoxLayout *>(this->layout());
            panelLayout->replaceWidget(m_tabs, tabs);
            panelLayout->setAlignment(tabs, Qt::Alignment());
            m_tabs->hide();
            m_tabs->deleteLater();
            m_tabs = tabs;
            m_tabTypeId = type->id;
            connect(m_tabs, &SegmentedControl::activated, this,
                    [this](int index) {
                        if (!m_tabTypeId.isEmpty())
                            m_tabByType.insert(m_tabTypeId, index);
                        rebuild();
                    });
        }
        tabIndex = qBound(0, m_tabByType.value(type->id, 0),
                          int(type->tabs.size()) - 1);
        m_tabs->setCurrentIndex(tabIndex);
        m_tabs->show();
    }

    // ---- 参数卡：按 schema 分组（有页签只显示本页分组）----
    QStringList groups;
    for (const ParamDef &def : type->params)
        if (!groups.contains(def.group)
            && (type->tabs.isEmpty()
                || type->tabs.at(tabIndex).groups.contains(def.group)))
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
    if (m_tabs)
        m_tabs->setEnabled(!m_locked);
    // 滚轮转发过滤器装到内容区全部子控件（面板层一处实现）。
    for (QWidget *child : content->findChildren<QWidget *>())
        child->installEventFilter(this);
    m_building = false;
    if (savedScroll > 0) {
        QTimer::singleShot(0, this, [this, savedScroll] {
            if (m_scroll && m_scroll->verticalScrollBar())
                m_scroll->verticalScrollBar()->setValue(savedScroll);
        });
    }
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
        // 非法枚举值（工程手改/旧版本）显示为空（-1），不
        // 假装是第一项；用户选一项就改回合法值。
        combo->setCurrentIndex(index);
        PageShared::makeFullWidthRow(card, def.label, combo, tooltip);
        if (index < 0 && !value.toString().isEmpty())
            card->addWidget(PageShared::makeHintLabel(
                QStringLiteral("当前值「%1」不在可选列表里，"
                               "在上面选一项改回来。")
                    .arg(value.toString()),
                card->parentWidget()));
        connect(combo, &QComboBox::currentIndexChanged, this,
                [this, combo, key, nodeId](int idx) {
                    if (idx < 0)
                        return;
                    const QString chosen = combo->itemData(idx).toString();
                    // 抠像预设：套成具体参数（和桥 common.PRESETS
                    // 一致），套完每项还能再单改。预设里的导出
                    // 部分套到下游导出节点（没有下游就套图里全部
                    // 导出节点）；存档预设只有导出部分，以前是
                    // 空操作，现在真套并说明。
                    if (key == QStringLiteral("preset")) {
                        m_model->beginUndoGroup();
                        applyParam(key, chosen);
                        QVector<QPair<QString, QJsonValue>> matteParams;
                        QVector<QPair<QString, QJsonValue>> exportParams;
                        if (chosen == QStringLiteral("1080p_fast")) {
                            matteParams = {
                                {QStringLiteral("max_size"), 720},
                                {QStringLiteral("warmup"), 5}};
                            exportParams = {
                                {QStringLiteral("format"),
                                 QStringLiteral("png_sequence")}};
                        } else if (chosen
                                   == QStringLiteral("1080p_quality")) {
                            matteParams = {
                                {QStringLiteral("max_size"), 1080},
                                {QStringLiteral("warmup"), 10}};
                            exportParams = {
                                {QStringLiteral("format"),
                                 QStringLiteral("png_sequence")}};
                        } else if (chosen == QStringLiteral("4k_proxy")) {
                            matteParams = {
                                {QStringLiteral("max_size"), 1280},
                                {QStringLiteral("warmup"), 10}};
                            exportParams = {
                                {QStringLiteral("format"),
                                 QStringLiteral("exr_sequence")},
                                {QStringLiteral("exr_compression"),
                                 QStringLiteral("ZIP")}};
                        } else if (chosen == QStringLiteral("archive")) {
                            exportParams = {
                                {QStringLiteral("format"),
                                 QStringLiteral("exr_sequence")},
                                {QStringLiteral("exr_bit_depth"),
                                 QStringLiteral("16f")},
                                {QStringLiteral("exr_compression"),
                                 QStringLiteral("PIZ")}};
                        }
                        for (const auto &param : matteParams)
                            applyParam(param.first, param.second);
                        QStringList exportIds;
                        for (const QString &down :
                             m_model->allDownstream(nodeId)) {
                            const NodeInstance *downNode =
                                m_model->node(down);
                            if (downNode
                                && downNode->typeId
                                       == QStringLiteral("export"))
                                exportIds.append(down);
                        }
                        if (exportIds.isEmpty())
                            for (const NodeInstance &candidate :
                                 m_model->nodes())
                                if (candidate.typeId
                                    == QStringLiteral("export"))
                                    exportIds.append(candidate.id);
                        for (const QString &exportId : exportIds)
                            for (const auto &param : exportParams)
                                applyParamTo(exportId, param.first,
                                             param.second);
                        m_model->endUndoGroup();
                        if (!exportParams.isEmpty())
                            emit statusMessage(
                                exportIds.isEmpty()
                                    ? QStringLiteral(
                                          "预设已套抠像参数；图里没有"
                                          "导出节点，导出部分没地方套，"
                                          "加个导出节点再选一次预设。")
                                    : QStringLiteral(
                                          "预设已套好：抠像参数在这里，"
                                          "导出格式已套到导出节点"
                                          "（选中导出节点能看/能改）。"),
                                exportIds.isEmpty());
                        if (m_nodeId == nodeId)
                            rebuild();
                    } else {
                        applyParam(key, chosen);
                    }
                });
        control = combo;
    } else if (def.type == ParamType::Int
               && def.maxValue - def.minValue <= 10000) {
        ScaleSlider *slider = nullptr;
        const bool isDepth = key == QStringLiteral("depth");
        const bool isMaxSize = key == QStringLiteral("max_size");
        int initial = int(std::round(clampedValue(def, value)));
        if (isDepth) // 位深只允许 8/16/32，显示先吸附
            initial = initial <= 12 ? 8 : (initial <= 24 ? 16 : 32);
        // 拖拽步长按范围放大：max_size 这种大范围一步 1
        // 要拖几千像素，按范围给 5/10 一步（Shift 还能精细）。
        const double range = def.maxValue - def.minValue;
        const int dragStep = isDepth ? 8
            : range >= 4000 ? 10 : range >= 1000 ? 5 : 1;
        card->addLayout(PageShared::makeSliderRow(
            def.label, int(def.minValue), int(def.maxValue),
            isDepth ? 8 : qMax(1, int(def.step)), initial, QString(),
            tooltip, &slider, nullptr,
            [isMaxSize](int v) {
                return isMaxSize && v == -1
                    ? QStringLiteral("不限")
                    : QString::number(v);
            },
            dragStep,
            [def, isDepth, isMaxSize](const QString &text, int *out) {
                const QString trimmed = text.trimmed();
                if (isMaxSize && trimmed == QStringLiteral("不限")) {
                    *out = -1;
                    return true;
                }
                bool ok = false;
                const double number = trimmed.toDouble(&ok);
                if (!ok || !std::isfinite(number))
                    return false;
                // 先钳 double 再转 int：大数钳到上限，
                // 不溢出成最小值；科学计数 toDouble 支持。
                int parsed = int(std::round(
                    qBound(def.minValue, number, def.maxValue)));
                if (isDepth)
                    parsed = parsed <= 12 ? 8
                        : (parsed <= 24 ? 16 : 32);
                *out = parsed;
                return true;
            },
            [this](const QString &message) {
                emit statusMessage(message, true);
            }));
        connect(slider, &QSlider::valueChanged, this,
                [this, key, slider, isDepth](int v) {
                    if (isDepth) {
                        const int snapped =
                            v <= 12 ? 8 : (v <= 24 ? 16 : 32);
                        if (snapped != v) {
                            const QSignalBlocker blocker(slider);
                            slider->setValue(snapped);
                        }
                        v = snapped;
                    }
                    applyParam(key, v);
                });
        control = slider;
    } else if (def.type == ParamType::Int) {
        auto *spin = new NumberInput(card->parentWidget());
        spin->setRange(int(def.minValue), int(def.maxValue));
        spin->setValue(int(std::round(clampedValue(def, value))));
        // 特殊值文本只给 min==-1 的参数（-1=不限/到结尾）；
        // 合成偏移 min=-100000 以前也显示"不限/到结尾"，错。
        // 文案取短的，窄面板不裁切。
        if (def.minValue == -1)
            spin->setSpecialValueText(
                key == QStringLiteral("out_frame")
                        || key == QStringLiteral("trim_out")
                        || key == QStringLiteral("global_out")
                    ? QStringLiteral("到结尾")
                    : QStringLiteral("不限"));
        card->addLayout(
            PageShared::labeledRow(def.label, spin, tooltip));
        // 大范围整数框同样 Blender 式拖拽：按住数字左右拖，
        // Shift 慢调、Ctrl 吸附到 10 的倍数、Esc 取消；
        // 单击照常打字。没接通置灰时拖拽自动拦下。
        PageShared::NumberDragSpec drag;
        drag.value = [spin] { return spin->value(); };
        drag.setValue = [spin](int v) { spin->setValue(v); };
        drag.minimum = int(def.minValue);
        drag.maximum = int(def.maxValue);
        drag.baseStep = 1;
        PageShared::installNumberDrag(spin, drag);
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
            int(std::round(clampedValue(def, value) * scale)),
            QString(), tooltip, &slider, nullptr,
            [scale, decimals](int v) {
                return QString::number(v / double(scale), 'f', decimals);
            },
            // 拖拽步长按显示位数：显示 25.00 时普通拖一步
            // 0.01、Shift 精细到内部最小单位 0.001、Ctrl
            // 吸附 0.1（位数增减，Blender 习惯）。
            qMax(1, int(std::pow(10.0,
                                 std::log10(double(scale)) - decimals))),
            [def, scale](const QString &text, int *out) {
                bool ok = false;
                const double number = text.trimmed().toDouble(&ok);
                // nan/inf/大数：拒绝或先钳 double 再转 int，
                // 不溢出成最小值；科学计数 toDouble 支持。
                if (!ok || !std::isfinite(number))
                    return false;
                *out = int(std::round(
                    qBound(def.minValue, number, def.maxValue)
                    * scale));
                return true;
            },
            [this](const QString &message) {
                emit statusMessage(message, true);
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
                : QStringLiteral("点下面按钮选文件"));
        PageShared::makeFullWidthRow(card, def.label, edit, tooltip);
        auto *row = new QHBoxLayout();
        row->setSpacing(6);
        auto addPick = [this, edit, key, row, card](
                           const QString &label, bool directory) {
            auto *action = new QAction(label, card->parentWidget());
            auto *button =
                new ActionButton(action, QString(), 0, card->parentWidget(),
                                 ActionButton::Appearance::Outline);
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
            edit->setText(primariesText(value));
            edit->setPlaceholderText(QStringLiteral(
                "留空不用；[红x,红y,…] 见提示"));
            PageShared::makeFullWidthRow(card, def.label, edit, tooltip);
            connect(edit, &QLineEdit::editingFinished, this,
                    [this, edit, key] {
                        const QString text = edit->text().trimmed();
                        if (text.isEmpty()) {
                            applyParam(key, QJsonValue());
                            return;
                        }
                        QJsonArray numbers;
                        if (!parsePrimaries(text, &numbers)) {
                            emit statusMessage(
                                QStringLiteral(
                                    "自定义原色填错了：要 8 个数，"
                                    "[红x,红y,绿x,绿y,蓝x,蓝y,白x,白y]，"
                                    "如 [0.64,0.33,0.30,0.60,0.15,"
                                    "0.06,0.3127,0.329]；也接受 "
                                    "{\"red\":[x,y],\"green\":[x,y],"
                                    "\"blue\":[x,y],\"white\":[x,y]}。"
                                    "没保存。"),
                                true);
                            return;
                        }
                        // 归一成 8 数数组存（桥只认这个口径），
                        // 框里也回写数组显示，三处口径一致。
                        applyParam(key, numbers);
                        edit->setText(primariesText(numbers));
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
