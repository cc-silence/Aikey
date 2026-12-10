// MatteBox 抠像/精修/导出页实现（第二部分，见 mattebox_pages.cpp 前半部分）。
// 单独一个文件是为了让每个手写文件保持在 1500 行以内（模板规矩）。
// 注意：这个文件和 mattebox_pages.cpp 编译进同一个目标，共享头文件里的类。

#include "mattebox_pages.h"

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/runtime_paths.h"
#include "../controls/action_button.h"
#include "../controls/markdown_view.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QUrl>
#include <QVBoxLayout>

namespace {

ActionButton *makeButton2(QAction **actionOut, const QString &text,
                          const QString &tooltip, bool enabled, QWidget *parent) {
    auto *action = new QAction(text, parent);
    action->setToolTip(tooltip);
    action->setEnabled(enabled);
    if (actionOut) {
        *actionOut = action;
    }
    return new ActionButton(action, QString(), 0, parent);
}

QVariant settingsValue2(const QString &key, const QVariant &fallback) {
    return RuntimePaths::settings().value(key, fallback);
}
void setSettingsValue2(const QString &key, const QVariant &value) {
    auto settings = RuntimePaths::settings();
    settings.setValue(key, value);
    settings.sync();
}

QHBoxLayout *labeledRow2(const QString &label, QWidget *control,
                         const QString &tooltip) {
    auto *row = new QHBoxLayout();
    auto *text = new QLabel(label);
    text->setToolTip(tooltip);
    control->setToolTip(tooltip);
    row->addWidget(text);
    row->addWidget(control, 1);
    return row;
}

QString bridgeErrorText2(const QJsonObject &error) {
    const QString message = error.value(QStringLiteral("message")).toString();
    if (message.isEmpty()) {
        return QStringLiteral("失败了（%1），看桥日志。")
            .arg(error.value(QStringLiteral("code")).toString());
    }
    return message;
}

}  // namespace

// ------------------------------------------------------------------ 抠像页
MattePage::MattePage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                     QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project) {
    auto *layout = new QVBoxLayout(this);
    m_presetCombo = new QComboBox(this);
    m_presetCombo->addItem(tr("1080p 画质（默认推荐）"), QStringLiteral("1080p_quality"));
    m_presetCombo->addItem(tr("1080p 快速"), QStringLiteral("1080p_fast"));
    m_presetCombo->addItem(tr("4K 代理"), QStringLiteral("4k_proxy"));
    m_presetCombo->addItem(tr("存档"), QStringLiteral("archive"));
    m_presetCombo->setToolTip(tr("预设：一键套一组参数，套完还能再单项改。"));
    m_modelCombo = new QComboBox(this);
    m_modelCombo->setToolTip(tr("模型：默认 MatAnyone 2。RVM 是商用安全备选，画质差一点。"));
    m_warmup = new QSpinBox(this);
    m_warmup->setRange(0, 30);
    m_warmup->setToolTip(tr("预热帧数（warmup）：首帧重复跑的次数。默认 10；首帧不稳调大。范围 0-30。"));
    m_erode = new QSpinBox(this);
    m_erode->setRange(0, 30);
    m_erode->setToolTip(tr("腐蚀（erode）：把 mask 往里缩的像素数。默认 10；头发在 mask 里面就调大。范围 0-30。"));
    m_dilate = new QSpinBox(this);
    m_dilate->setRange(0, 30);
    m_dilate->setToolTip(tr("膨胀（dilate）：把 mask 往外扩的像素数。默认 10；边缘丢了就调大。范围 0-30。"));
    m_maxSizeCombo = new QComboBox(this);
    m_maxSizeCombo->addItem(tr("1080（1080p 默认）"), 1080);
    m_maxSizeCombo->addItem(tr("720（快速）"), 720);
    m_maxSizeCombo->addItem(tr("1024"), 1024);
    m_maxSizeCombo->addItem(tr("1280（4K 代理）"), 1280);
    m_maxSizeCombo->addItem(tr("原片（不限）"), -1);
    m_maxSizeCombo->setToolTip(tr("最大边（max-size）：短边超过就降采样。1080p 默认 1080，4K 代理 1280；显存不够降到 720。"));
    m_memoryFrames = new QSpinBox(this);
    m_memoryFrames->setRange(1, 32);
    m_memoryFrames->setToolTip(tr("短期记忆帧数（memory frames）：越多时间越稳、显存越大。默认 8。Phase 2 接入，本版先置灰。"));
    m_memoryFrames->setEnabled(false);
    m_longTerm = new QCheckBox(tr("长期记忆（long-term memory）"), this);
    m_longTerm->setToolTip(tr("长期记忆：长镜头开，短镜头可关。默认开。Phase 2 接入，本版先置灰。"));
    m_longTerm->setEnabled(false);
    m_anchorEvery = new QSpinBox(this);
    m_anchorEvery->setRange(0, 240);
    m_anchorEvery->setToolTip(tr("锚点间隔（帧）：长镜头每 N 帧加一个锚点帧，前后双向传。默认 48；0 表示只用第 0 帧。Phase 2 接入，本版先置灰。"));
    m_anchorEvery->setEnabled(false);
    m_temporalSmooth = new QCheckBox(tr("时间平滑（temporal smooth）"), this);
    m_temporalSmooth->setToolTip(tr("时间平滑：平掉逐帧闪烁。默认开。"));
    m_smoothStrength = new QDoubleSpinBox(this);
    m_smoothStrength->setRange(0.0, 1.0);
    m_smoothStrength->setSingleStep(0.05);
    m_smoothStrength->setToolTip(tr("平滑强度：0-1，默认 0.55；越大越稳，越大越糊。"));
    m_deflicker = new QSpinBox(this);
    m_deflicker->setRange(0, 2);
    m_deflicker->setToolTip(tr("去闪烁半径：0 关，1 是 3 帧中值，2 是 5 帧。默认 1。Phase 2 接入，本版先置灰（时间平滑已接通，见下面）。"));
    m_deflicker->setEnabled(false);
    m_previewCombo = new QComboBox(this);
    m_previewCombo->addItems({tr("合成"), tr("前景"), tr("alpha（黑白）")});
    m_previewCombo->setToolTip(tr("预览模式：合成 / 前景 / alpha。检查头发先看 alpha。Phase 2 接入：本版抠像页没有预览图，只有文字结果，先置灰。"));
    m_previewCombo->setEnabled(false);
    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_outputView = new MarkdownView(this);
    m_outputView->setMarkdownText(tr("还没跑抠像。先在粗选页跟踪出第一帧 mask，再点“开始抠像”。"));
    m_statusLabel = new QLabel(tr("就绪"), this);

    auto *toolbar = new QHBoxLayout();
    m_matteButton = makeButton2(nullptr, tr("开始抠像（Ctrl+R）"),
                                tr("用第一帧 mask 跑 MatAnyone 2，全片出软 alpha。"), true, this);
    m_cancelButton = makeButton2(nullptr, tr("取消"),
                                 tr("Phase 2 接通：取消正在跑的抠像。现在还不能取消，跑完再改参数重跑。"),
                                 false, this);
    toolbar->addWidget(m_matteButton);
    toolbar->addWidget(m_cancelButton);
    toolbar->addStretch();

    layout->addLayout(labeledRow2(tr("预设"), m_presetCombo,
                                  tr("预设：一键套一组参数，套完还能再单项改。")));
    layout->addLayout(labeledRow2(tr("模型"), m_modelCombo,
                                  tr("模型：默认 MatAnyone 2。RVM 是商用安全备选，画质差一点。")));
    layout->addLayout(labeledRow2(tr("预热帧数（warmup）"), m_warmup,
                                  tr("预热帧数（warmup）：首帧重复跑的次数。默认 10；首帧不稳调大。范围 0-30。")));
    layout->addLayout(labeledRow2(tr("腐蚀（erode）"), m_erode,
                                  tr("腐蚀（erode）：把 mask 往里缩的像素数。默认 10；头发在 mask 里面就调大。范围 0-30。")));
    layout->addLayout(labeledRow2(tr("膨胀（dilate）"), m_dilate,
                                  tr("膨胀（dilate）：把 mask 往外扩的像素数。默认 10；边缘丢了就调大。范围 0-30。")));
    layout->addLayout(labeledRow2(tr("最大边（max-size）"), m_maxSizeCombo,
                                  tr("最大边（max-size）：短边超过就降采样。1080p 默认 1080，4K 代理 1280；显存不够降到 720。")));
    layout->addLayout(labeledRow2(tr("短期记忆帧数"), m_memoryFrames,
                                  tr("短期记忆帧数（memory frames）：越多时间越稳、显存越大。默认 8。范围 1-32。")));
    auto *checkRow = new QHBoxLayout();
    checkRow->addWidget(m_longTerm);
    checkRow->addWidget(m_temporalSmooth);
    checkRow->addStretch();
    layout->addLayout(checkRow);
    layout->addLayout(labeledRow2(tr("锚点间隔（帧）"), m_anchorEvery,
                                  tr("锚点间隔（帧）：长镜头每 N 帧加一个锚点帧，前后双向传。默认 48；0 表示只用第 0 帧。")));
    layout->addLayout(labeledRow2(tr("平滑强度"), m_smoothStrength,
                                  tr("平滑强度：0-1，默认 0.55；越大越稳，越大越糊。")));
    layout->addLayout(labeledRow2(tr("去闪烁半径"), m_deflicker,
                                  tr("去闪烁半径：0 关，1 是 3 帧中值，2 是 5 帧。默认 1。")));
    layout->addLayout(labeledRow2(tr("预览模式"), m_previewCombo,
                                  tr("预览模式：合成 / 前景 / alpha。检查头发先看 alpha。")));
    layout->addLayout(toolbar);
    layout->addWidget(m_progress);
    layout->addWidget(m_outputView, 1);
    layout->addWidget(m_statusLabel);

    connect(m_presetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MattePage::onPresetChanged);
    connect(m_matteButton, &ActionButton::clicked, this, &MattePage::onMatteClicked);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &MattePage::onBridgeRequestFinished);
    auto *shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+R")), this);
    connect(shortcut, &QShortcut::activated, this, &MattePage::onMatteClicked);
    loadParams();
    // 参数改了就存：页面切换会销毁本页，以前只在点“开始抠像”时才存，
    // 改完参数直接切页就全丢了。
    for (QSpinBox *spin : {m_warmup, m_erode, m_dilate, m_memoryFrames,
                           m_anchorEvery, m_deflicker}) {
        connect(spin, QOverload<int>::of(&QSpinBox::valueChanged),
                this, &MattePage::saveParams);
    }
    connect(m_longTerm, &QCheckBox::toggled, this, &MattePage::saveParams);
    connect(m_temporalSmooth, &QCheckBox::toggled, this, &MattePage::saveParams);
    connect(m_smoothStrength, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, &MattePage::saveParams);
    connect(m_maxSizeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MattePage::saveParams);
    connect(m_modelCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MattePage::saveParams);
    refreshModels();
}

void MattePage::loadParams() {
    m_warmup->setValue(settingsValue2("mattebox/matte/warmup", 10).toInt());
    m_erode->setValue(settingsValue2("mattebox/matte/erode", 10).toInt());
    m_dilate->setValue(settingsValue2("mattebox/matte/dilate", 10).toInt());
    m_memoryFrames->setValue(settingsValue2("mattebox/matte/memory_frames", 8).toInt());
    m_longTerm->setChecked(settingsValue2("mattebox/matte/long_term", true).toBool());
    m_anchorEvery->setValue(settingsValue2("mattebox/matte/anchor_every", 48).toInt());
    m_temporalSmooth->setChecked(settingsValue2("mattebox/matte/temporal_smooth", true).toBool());
    m_smoothStrength->setValue(settingsValue2("mattebox/matte/smooth_strength", 0.55).toDouble());
    m_deflicker->setValue(settingsValue2("mattebox/matte/deflicker", 1).toInt());
    const int maxSize = settingsValue2("mattebox/matte/max_size", 1080).toInt();
    const int idx = m_maxSizeCombo->findData(maxSize);
    m_maxSizeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
}

void MattePage::saveParams() {
    setSettingsValue2("mattebox/matte/warmup", m_warmup->value());
    setSettingsValue2("mattebox/matte/erode", m_erode->value());
    setSettingsValue2("mattebox/matte/dilate", m_dilate->value());
    setSettingsValue2("mattebox/matte/memory_frames", m_memoryFrames->value());
    setSettingsValue2("mattebox/matte/long_term", m_longTerm->isChecked());
    setSettingsValue2("mattebox/matte/anchor_every", m_anchorEvery->value());
    setSettingsValue2("mattebox/matte/temporal_smooth", m_temporalSmooth->isChecked());
    setSettingsValue2("mattebox/matte/smooth_strength", m_smoothStrength->value());
    setSettingsValue2("mattebox/matte/deflicker", m_deflicker->value());
    setSettingsValue2("mattebox/matte/max_size", m_maxSizeCombo->currentData().toInt());
    // 模型下拉是异步从桥里读的：没读回来之前 currentData 是空的，
    // 别把空字符串存进去盖掉上次选的模型。
    const QString model = m_modelCombo->currentData().toString();
    if (!model.isEmpty()) {
        setSettingsValue2("mattebox/matte/model", model);
    }
}

void MattePage::refreshModels() {
    if (m_pendingRequest != -1) {
        return;
    }
    m_pendingAction = QStringLiteral("loadModels");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("getModelStatus"), {});
}

void MattePage::onPresetChanged(int index) {
    Q_UNUSED(index)
    const QString preset = m_presetCombo->currentData().toString();
    if (preset == QStringLiteral("1080p_fast")) {
        m_maxSizeCombo->setCurrentIndex(m_maxSizeCombo->findData(720));
        m_warmup->setValue(5);
    } else if (preset == QStringLiteral("1080p_quality")) {
        m_maxSizeCombo->setCurrentIndex(m_maxSizeCombo->findData(1080));
        m_warmup->setValue(10);
    } else if (preset == QStringLiteral("4k_proxy")) {
        m_maxSizeCombo->setCurrentIndex(m_maxSizeCombo->findData(1280));
        m_warmup->setValue(10);
    }
    // “存档”预设只改导出格式，不动抠像参数。
    saveParams();
}

void MattePage::onMatteClicked() {
    if (m_pendingRequest != -1) {
        return;
    }
    if (m_project->videoPath.isEmpty() || m_project->maskPath.isEmpty()) {
        m_statusLabel->setText(tr("先在粗选页跟踪出第一帧 mask，再来抠像"));
        return;
    }
    saveParams();
    QJsonObject params;
    params[QStringLiteral("video")] = m_project->videoPath;
    params[QStringLiteral("mask")] = m_project->maskPath;
    params[QStringLiteral("model")] = m_modelCombo->currentData().toString();
    params[QStringLiteral("warmup")] = m_warmup->value();
    params[QStringLiteral("erode")] = m_erode->value();
    params[QStringLiteral("dilate")] = m_dilate->value();
    params[QStringLiteral("max_size")] = m_maxSizeCombo->currentData().toInt();
    // memory_frames / long_term_memory / anchor_every_n_frames /
    // deflicker_radius 还没接进 runner（Phase 2），以前照发不误，
    // 界面看着能调、实际全忽略。现在不发了，控件也已置灰。
    params[QStringLiteral("temporal_smooth")] = m_temporalSmooth->isChecked();
    params[QStringLiteral("temporal_smooth_strength")] = m_smoothStrength->value();
    params[QStringLiteral("out_dir")] =
        QDir(m_project->outDir).filePath(QStringLiteral("matte"));
    m_pendingAction = QStringLiteral("matte");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("matanyone2Matte"), params,
                                             3600000);
    if (m_pendingRequest != -1) {
        setBusy(true);
    }
}

void MattePage::setBusy(bool busy) {
    m_matteButton->setEnabled(!busy);
    m_statusLabel->setText(busy ? tr("正在抠像…（时间比较长，别关窗口）") : tr("就绪"));
}

void MattePage::onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload) {
    if (id != m_pendingRequest) {
        return;
    }
    m_pendingRequest = -1;
    setBusy(false);
    if (m_pendingAction == QStringLiteral("loadModels")) {
        if (ok) {
            const QJsonArray models = payload.value(QStringLiteral("models")).toArray();
            const QString saved = settingsValue2("mattebox/matte/model",
                                                 "matanyone2").toString();
            for (const QJsonValue &v : models) {
                const QJsonObject m = v.toObject();
                const QString module = m.value(QStringLiteral("module")).toString();
                if (module != QStringLiteral("matanyone2") &&
                    module != QStringLiteral("rvm")) {
                    continue;
                }
                // RVM 还是 Phase 2：桥会直接拦下，界面上先标清楚，
                // 别让用户以为选了就能跑。
                const QString suffix = m.value(QStringLiteral("installed")).toBool()
                    ? QString()
                    : tr("（未下载）");
                const QString label = QStringLiteral("%1（%2）%3%4")
                                          .arg(m.value(QStringLiteral("name")).toString(),
                                               m.value(QStringLiteral("remark")).toString(),
                                               suffix,
                                               module == QStringLiteral("rvm")
                                                   ? tr("（Phase 2 未接通）")
                                                   : QString());
                m_modelCombo->addItem(label, m.value(QStringLiteral("id")).toString());
                if (m.value(QStringLiteral("id")).toString() == saved) {
                    m_modelCombo->setCurrentIndex(m_modelCombo->count() - 1);
                }
            }
        }
        return;
    }
    if (!ok) {
        m_outputView->setMarkdownText(bridgeErrorText2(payload));
        m_statusLabel->setText(tr("抠像失败"));
        return;
    }
    const QJsonArray fg = payload.value(QStringLiteral("fg")).toArray();
    const QJsonArray alpha = payload.value(QStringLiteral("alpha")).toArray();
    if (!fg.isEmpty()) {
        m_project->fgPattern = QFileInfo(fg.first().toString()).absolutePath() +
                               QStringLiteral("/fg_%04d.png");
    }
    if (!alpha.isEmpty()) {
        m_project->alphaPattern = QFileInfo(alpha.first().toString()).absolutePath() +
                                  QStringLiteral("/alpha_%04d.png");
    }
    m_progress->setValue(100);
    m_outputView->setMarkdownText(tr("抠像完成：前景 %1 帧，alpha %2 帧。\n\n去精修页看有问题的帧，或去导出页出序列。")
                                      .arg(fg.size())
                                      .arg(alpha.size()));
    m_statusLabel->setText(tr("抠像完成"));
}

// ------------------------------------------------------------------ 精修页
RefinePage::RefinePage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project) {
    auto *layout = new QVBoxLayout(this);
    m_frameSpin = new QSpinBox(this);
    m_frameSpin->setRange(0, 1000000);
    m_frameSpin->setToolTip(tr("关键帧：第几帧有问题就修第几帧，不要全片跑。"));
    m_modelCombo = new QComboBox(this);
    m_modelCombo->setToolTip(tr("模型：默认 ViTMatte 大版，头发丝更细。"));
    m_threshold = new QDoubleSpinBox(this);
    m_threshold->setRange(0.0, 1.0);
    m_threshold->setSingleStep(0.05);
    m_threshold->setToolTip(tr("切分阈值（threshold）：粗 mask 在哪切开。默认 0.5；粗 mask 太胖调高。范围 0-1。"));
    m_coreErode = new QSpinBox(this);
    m_coreErode->setRange(0, 64);
    m_coreErode->setToolTip(tr("核心腐蚀（core_erode）：白区往里缩的像素。默认 10；头发在粗 mask 里面就调大。范围 0-64。"));
    m_outerDilate = new QSpinBox(this);
    m_outerDilate->setRange(0, 64);
    m_outerDilate->setToolTip(tr("外扩（outer_dilate）：灰带往外扩的像素。默认 10；头发松调到 32。范围 0-64。"));
    m_despill = new QCheckBox(tr("去溢色（despill）"), this);
    m_despill->setToolTip(tr("去溢色：绿边/蓝边明显才开。默认关。"));
    m_despillStrength = new QSpinBox(this);
    m_despillStrength->setRange(0, 100);
    m_despillStrength->setToolTip(tr("去溢色强度：0-100，默认 50。"));
    m_feather = new QSpinBox(this);
    m_feather->setRange(0, 5);
    m_feather->setToolTip(tr("羽化：边缘柔和几个像素。默认 0。范围 0-5。"));
    m_blurRadius = new QSpinBox(this);
    m_blurRadius->setRange(0, 5);
    m_blurRadius->setToolTip(tr("模糊半径：边缘模糊几个像素。默认 0。范围 0-5。"));
    m_shrinkExpand = new QSpinBox(this);
    m_shrinkExpand->setRange(-5, 5);
    m_shrinkExpand->setToolTip(tr("收缩/扩张：负数往里缩，正数往外扩。默认 0。范围 -5 到 +5。"));

    auto *toolbar = new QHBoxLayout();
    m_refineButton = makeButton2(nullptr, tr("对这帧精修"),
                                 tr("用 ViTMatte 精修选中的关键帧。"), true, this);
    m_undoButton = makeButton2(nullptr, tr("撤销"),
                               tr("把这帧的 alpha 还原成精修之前。"), false, this);
    m_resetButton = makeButton2(nullptr, tr("重置这帧"),
                                tr("恢复默认参数，清空这帧的精修结果。"), true, this);
    toolbar->addWidget(m_refineButton);
    toolbar->addWidget(m_undoButton);
    toolbar->addWidget(m_resetButton);
    toolbar->addStretch();
    m_statusLabel = new QLabel(tr("就绪：只修有问题的关键帧"), this);

    layout->addLayout(labeledRow2(tr("关键帧"), m_frameSpin,
                                  tr("关键帧：第几帧有问题就修第几帧，不要全片跑。")));
    layout->addLayout(labeledRow2(tr("模型"), m_modelCombo,
                                  tr("模型：默认 ViTMatte 大版，头发丝更细。")));
    layout->addLayout(labeledRow2(tr("切分阈值（threshold）"), m_threshold,
                                  tr("切分阈值（threshold）：粗 mask 在哪切开。默认 0.5；粗 mask 太胖调高。范围 0-1。")));
    layout->addLayout(labeledRow2(tr("核心腐蚀（core_erode）"), m_coreErode,
                                  tr("核心腐蚀（core_erode）：白区往里缩的像素。默认 10；头发在粗 mask 里面就调大。范围 0-64。")));
    layout->addLayout(labeledRow2(tr("外扩（outer_dilate）"), m_outerDilate,
                                  tr("外扩（outer_dilate）：灰带往外扩的像素。默认 10；头发松调到 32。范围 0-64。")));
    auto *despillRow = new QHBoxLayout();
    despillRow->addWidget(m_despill);
    despillRow->addWidget(m_despillStrength);
    despillRow->addStretch();
    layout->addLayout(despillRow);
    layout->addLayout(labeledRow2(tr("羽化（px）"), m_feather,
                                  tr("羽化：边缘柔和几个像素。默认 0。范围 0-5。")));
    layout->addLayout(labeledRow2(tr("模糊半径（px）"), m_blurRadius,
                                  tr("模糊半径：边缘模糊几个像素。默认 0。范围 0-5。")));
    layout->addLayout(labeledRow2(tr("收缩/扩张（px）"), m_shrinkExpand,
                                  tr("收缩/扩张：负数往里缩，正数往外扩。默认 0。范围 -5 到 +5。")));
    layout->addLayout(toolbar);
    layout->addWidget(m_statusLabel);
    layout->addStretch();

    connect(m_refineButton, &ActionButton::clicked, this, &RefinePage::onRefineClicked);
    connect(m_undoButton, &ActionButton::clicked, this, &RefinePage::onUndoClicked);
    connect(m_resetButton, &ActionButton::clicked, this, &RefinePage::onResetClicked);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &RefinePage::onBridgeRequestFinished);
    loadParams();
    // 参数改了就存：页面切换会销毁本页。
    connect(m_threshold, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, &RefinePage::saveParams);
    for (QSpinBox *spin : {m_frameSpin, m_coreErode, m_outerDilate,
                           m_despillStrength, m_feather, m_blurRadius,
                           m_shrinkExpand}) {
        connect(spin, QOverload<int>::of(&QSpinBox::valueChanged),
                this, &RefinePage::saveParams);
    }
    connect(m_despill, &QCheckBox::toggled, this, &RefinePage::saveParams);
    connect(m_modelCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &RefinePage::saveParams);
    refreshModels();
}

void RefinePage::loadParams() {
    m_frameSpin->setValue(settingsValue2("mattebox/refine/frame", 0).toInt());
    m_threshold->setValue(settingsValue2("mattebox/refine/threshold", 0.5).toDouble());
    m_coreErode->setValue(settingsValue2("mattebox/refine/core_erode", 10).toInt());
    m_outerDilate->setValue(settingsValue2("mattebox/refine/outer_dilate", 10).toInt());
    m_despill->setChecked(settingsValue2("mattebox/refine/despill", false).toBool());
    m_despillStrength->setValue(settingsValue2("mattebox/refine/despill_strength", 50).toInt());
    m_feather->setValue(settingsValue2("mattebox/refine/feather", 0).toInt());
    m_blurRadius->setValue(settingsValue2("mattebox/refine/blur_radius", 0).toInt());
    m_shrinkExpand->setValue(settingsValue2("mattebox/refine/shrink_expand", 0).toInt());
}

void RefinePage::saveParams() {
    setSettingsValue2("mattebox/refine/frame", m_frameSpin->value());
    setSettingsValue2("mattebox/refine/threshold", m_threshold->value());
    setSettingsValue2("mattebox/refine/core_erode", m_coreErode->value());
    setSettingsValue2("mattebox/refine/outer_dilate", m_outerDilate->value());
    setSettingsValue2("mattebox/refine/despill", m_despill->isChecked());
    setSettingsValue2("mattebox/refine/despill_strength", m_despillStrength->value());
    setSettingsValue2("mattebox/refine/feather", m_feather->value());
    setSettingsValue2("mattebox/refine/blur_radius", m_blurRadius->value());
    setSettingsValue2("mattebox/refine/shrink_expand", m_shrinkExpand->value());
    // 模型下拉是异步从桥里读的：没读回来之前 currentData 是空的，
    // 别把空字符串存进去盖掉上次选的模型。
    const QString model = m_modelCombo->currentData().toString();
    if (!model.isEmpty()) {
        setSettingsValue2("mattebox/refine/model", model);
    }
}

void RefinePage::refreshModels() {
    if (m_pendingRequest != -1) {
        return;
    }
    m_pendingAction = QStringLiteral("loadModels");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("getModelStatus"), {});
}

void RefinePage::onRefineClicked() {
    if (m_pendingRequest != -1) {
        return;
    }
    if (m_project->frameDir.isEmpty() || m_project->maskPath.isEmpty()) {
        m_statusLabel->setText(tr("先跑完粗选跟踪，再来修有问题的帧"));
        return;
    }
    const int frame = m_frameSpin->value();
    if (frame < 0 || (m_project->frames > 0 && frame >= m_project->frames)) {
        m_statusLabel->setText(tr("关键帧号超出范围：这段片子共 %1 帧")
                                   .arg(m_project->frames));
        return;
    }
    saveParams();
    // runner 要的是 image（关键帧图）/ mask（这帧的粗 mask）/ out（输出 alpha），
    // 以前发的是 frame / frame_dir / alpha_pattern，runner 收不到 image
    // 和 mask，必报“找不到关键帧图片或粗 mask”。
    const QString image = QDir(m_project->frameDir)
                              .filePath(QStringLiteral("frame_%04d.png").arg(frame));
    const QString mask = QDir(QFileInfo(m_project->maskPath).absolutePath())
                             .filePath(QStringLiteral("mask_%04d.png").arg(frame));
    if (!QFile::exists(image)) {
        m_statusLabel->setText(tr("找不到第 %1 帧的图片：%2").arg(frame).arg(image));
        return;
    }
    if (!QFile::exists(mask)) {
        m_statusLabel->setText(tr("找不到第 %1 帧的粗 mask：%2，先在粗选页跟踪")
                                   .arg(frame).arg(mask));
        return;
    }
    const QString out = QDir(QDir(m_project->outDir).filePath(QStringLiteral("refined")))
                            .filePath(QStringLiteral("alpha_%04d.png").arg(frame));
    // 撤销备份必须在精修之前做：以前是精修完把新 alpha 拷成 .bak，
    // 撤销等于把新 alpha 拷回新 alpha，根本没撤销。
    m_lastAlphaPath = out;
    m_undoAlphaPath.clear();
    if (QFile::exists(out)) {
        m_undoAlphaPath = out + QStringLiteral(".bak");
        QFile::remove(m_undoAlphaPath);  // copy 不覆盖已存在的文件，先删旧备份
        if (!QFile::copy(out, m_undoAlphaPath)) {
            m_undoAlphaPath.clear();
        }
    }
    QJsonObject params;
    params[QStringLiteral("model")] = m_modelCombo->currentData().toString();
    params[QStringLiteral("image")] = image;
    params[QStringLiteral("mask")] = mask;
    params[QStringLiteral("out")] = out;
    params[QStringLiteral("threshold")] = m_threshold->value();
    params[QStringLiteral("core_erode")] = m_coreErode->value();
    params[QStringLiteral("outer_dilate")] = m_outerDilate->value();
    params[QStringLiteral("despill")] = m_despill->isChecked();
    params[QStringLiteral("despill_strength")] = m_despillStrength->value();
    params[QStringLiteral("feather")] = m_feather->value();
    params[QStringLiteral("blur_radius")] = m_blurRadius->value();
    params[QStringLiteral("shrink_expand")] = m_shrinkExpand->value();
    m_pendingAction = QStringLiteral("refine");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("vitmatteRefine"), params,
                                             600000);
    if (m_pendingRequest != -1) {
        setBusy(true);
    }
}

void RefinePage::onUndoClicked() {
    if (m_undoAlphaPath.isEmpty() || m_lastAlphaPath.isEmpty() ||
        !QFile::exists(m_undoAlphaPath)) {
        return;
    }
    // 先拷到临时文件、确认拷好了，再替换原文件：以前是删了原文件再拷，
    // 拷失败（比如磁盘满了）原文件就没了，找不回来。
    const QString tmp = m_lastAlphaPath + QStringLiteral(".undo_tmp");
    QFile::remove(tmp);  // 上次失败可能留了临时文件，copy 不覆盖，先清掉
    if (!QFile::copy(m_undoAlphaPath, tmp)) {
        m_statusLabel->setText(tr("撤销失败：备份文件拷不出来，可能是磁盘满了"));
        return;
    }
    if (QFile::exists(m_lastAlphaPath) && !QFile::remove(m_lastAlphaPath)) {
        QFile::remove(tmp);
        m_statusLabel->setText(tr("撤销失败：删不掉现在的 alpha 文件"));
        return;
    }
    if (!QFile::rename(tmp, m_lastAlphaPath)) {
        m_statusLabel->setText(tr("撤销失败：还原文件时出错"));
        return;
    }
    m_undoButton->setEnabled(false);
    m_statusLabel->setText(tr("已撤销这帧的精修"));
}

void RefinePage::onResetClicked() {
    m_threshold->setValue(0.5);
    m_coreErode->setValue(10);
    m_outerDilate->setValue(10);
    m_despill->setChecked(false);
    m_despillStrength->setValue(50);
    m_feather->setValue(0);
    m_blurRadius->setValue(0);
    m_shrinkExpand->setValue(0);
    saveParams();
    m_statusLabel->setText(tr("已重置为默认值"));
}

void RefinePage::setBusy(bool busy) {
    m_refineButton->setEnabled(!busy);
    m_statusLabel->setText(busy ? tr("正在精修这帧…") : tr("就绪"));
}

void RefinePage::onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload) {
    if (id != m_pendingRequest) {
        return;
    }
    m_pendingRequest = -1;
    setBusy(false);
    if (m_pendingAction == QStringLiteral("loadModels")) {
        if (ok) {
            const QJsonArray models = payload.value(QStringLiteral("models")).toArray();
            const QString saved = settingsValue2("mattebox/refine/model",
                                                 "vitmatte_base").toString();
            for (const QJsonValue &v : models) {
                const QJsonObject m = v.toObject();
                if (m.value(QStringLiteral("module")).toString() != QStringLiteral("vitmatte")) {
                    continue;
                }
                const QString label = QStringLiteral("%1（%2）%3")
                                          .arg(m.value(QStringLiteral("name")).toString(),
                                               m.value(QStringLiteral("remark")).toString(),
                                               m.value(QStringLiteral("installed")).toBool()
                                                   ? QString()
                                                   : tr("（未下载）"));
                m_modelCombo->addItem(label, m.value(QStringLiteral("id")).toString());
                if (m.value(QStringLiteral("id")).toString() == saved) {
                    m_modelCombo->setCurrentIndex(m_modelCombo->count() - 1);
                }
            }
        }
        return;
    }
    if (!ok) {
        m_statusLabel->setText(tr("精修失败：") + bridgeErrorText2(payload));
        return;
    }
    m_lastAlphaPath = payload.value(QStringLiteral("alpha")).toString();
    // 撤销只在精修前备过份时才可用：备份是 onRefineClicked 里拷的旧 alpha，
    // 这里不要再把新 alpha 拷成 .bak（以前就是这么干的，撤销等于没撤）。
    m_undoButton->setEnabled(!m_undoAlphaPath.isEmpty() &&
                             QFile::exists(m_undoAlphaPath));
    QString done = tr("精修完成：%1，未知带宽 %2px")
                       .arg(m_lastAlphaPath)
                       .arg(payload.value(QStringLiteral("trimap_band")).toInt());
    const QString despilled = payload.value(QStringLiteral("despilled_image")).toString();
    if (!despilled.isEmpty()) {
        done += tr("\n去溢色后的关键帧：%1").arg(despilled);
    }
    m_statusLabel->setText(done);
}

// ------------------------------------------------------------------ 导出页
ExportPage::ExportPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project) {
    auto *layout = new QVBoxLayout(this);
    m_formatCombo = new QComboBox(this);
    m_formatCombo->addItem(tr("PNG 序列（前景 + alpha，Nuke / AE 通用）"),
                           QStringLiteral("png_sequence"));
    m_formatCombo->addItem(tr("EXR 序列（Nuke 推荐）"), QStringLiteral("exr_sequence"));
    m_formatCombo->addItem(tr("ProRes 4444 MOV（带 alpha，Resolve / AE 直接拖）"),
                           QStringLiteral("prores4444"));
    m_formatCombo->setToolTip(tr("导出格式：PNG 序列最通用，EXR 给 Nuke，ProRes 4444 给 Resolve / AE。"));
    m_bitDepthCombo = new QComboBox(this);
    m_bitDepthCombo->addItem(tr("16f（半浮点，生产主力，文件小一半）"), QStringLiteral("16f"));
    m_bitDepthCombo->addItem(tr("32f（全浮点，真需要全精度才用）"), QStringLiteral("32f"));
    m_bitDepthCombo->setToolTip(tr("位深：16f 是生产主力；32f 只有真需要全精度时才用。"));
    m_compressionCombo = new QComboBox(this);
    m_compressionCombo->setToolTip(tr("EXR 压缩：默认 ZIP（无损，最常用）。有颗粒用 PIZ；要小文件看效果用 DWAA。"));
    m_dwaQuality = new QSlider(Qt::Horizontal, this);
    m_dwaQuality->setRange(0, 100);
    m_dwaQuality->setValue(45);
    m_dwaQuality->setToolTip(tr("DWAA/DWAB 质量：0-100，默认 45；数字越小画质越好、文件越大。"));
    m_dwaLabel = new QLabel(tr("DWAA 质量：45"), this);
    m_outDirEdit = new QLineEdit(this);
    m_outDirEdit->setToolTip(tr("输出目录：按镜头名自动建子文件夹。"));
    m_prefixEdit = new QLineEdit(QStringLiteral("clip"), this);
    m_prefixEdit->setToolTip(tr("文件名前缀：如 clip_fg_0000.png。"));
    m_fpsSpin = new QSpinBox(this);
    m_fpsSpin->setRange(1, 120);
    m_fpsSpin->setValue(25);
    m_fpsSpin->setToolTip(tr("帧率：跟原片走，默认 25。"));
    m_fgCheck = new QCheckBox(tr("前景序列"), this);
    m_fgCheck->setChecked(true);
    m_alphaCheck = new QCheckBox(tr("alpha 序列"), this);
    m_alphaCheck->setChecked(true);
    m_previewCheck = new QCheckBox(tr("合成预览视频（只看效果，不当正式输出）"), this);
    m_outputView = new MarkdownView(this);
    m_outputView->setMarkdownText(tr("还没导出。先跑完抠像，再选格式导出。\n\nNuke 建议用 PNG / EXR 序列，别用 MOV；Resolve / AE 可以直接拖 ProRes 4444。"));
    m_statusLabel = new QLabel(tr("就绪"), this);

    auto *toolbar = new QHBoxLayout();
    m_exportButton = makeButton2(nullptr, tr("开始导出"),
                                 tr("按上面选的格式导出前景 + alpha。"), true, this);
    m_openFolderButton = makeButton2(nullptr, tr("打开输出文件夹"),
                                     tr("在文件管理器里打开输出目录。"), true, this);
    toolbar->addWidget(m_exportButton);
    toolbar->addWidget(m_openFolderButton);
    toolbar->addStretch();

    layout->addLayout(labeledRow2(tr("导出格式"), m_formatCombo,
                                  tr("导出格式：PNG 序列最通用，EXR 给 Nuke，ProRes 4444 给 Resolve / AE。")));
    layout->addLayout(labeledRow2(tr("EXR 位深"), m_bitDepthCombo,
                                  tr("位深：16f 是生产主力；32f 只有真需要全精度时才用。")));
    layout->addLayout(labeledRow2(tr("EXR 压缩"), m_compressionCombo,
                                  tr("EXR 压缩：默认 ZIP（无损，最常用）。有颗粒用 PIZ；要小文件看效果用 DWAA。")));
    auto *dwaRow = new QHBoxLayout();
    dwaRow->addWidget(m_dwaLabel);
    dwaRow->addWidget(m_dwaQuality, 1);
    layout->addLayout(dwaRow);
    auto *dirRow = new QHBoxLayout();
    dirRow->addWidget(new QLabel(tr("输出目录")));
    dirRow->addWidget(m_outDirEdit, 1);
    auto *chooseDirButton = makeButton2(nullptr, tr("选择…"), tr("选输出目录。"), true, this);
    dirRow->addWidget(chooseDirButton);
    layout->addLayout(dirRow);
    layout->addLayout(labeledRow2(tr("文件名前缀"), m_prefixEdit,
                                  tr("文件名前缀：如 clip_fg_0000.png。")));
    layout->addLayout(labeledRow2(tr("帧率"), m_fpsSpin,
                                  tr("帧率：跟原片走，默认 25。")));
    auto *checkRow = new QHBoxLayout();
    checkRow->addWidget(m_fgCheck);
    checkRow->addWidget(m_alphaCheck);
    checkRow->addWidget(m_previewCheck);
    checkRow->addStretch();
    layout->addLayout(checkRow);
    layout->addLayout(toolbar);
    layout->addWidget(m_outputView, 1);
    layout->addWidget(m_statusLabel);

    connect(m_formatCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::onFormatChanged);
    connect(m_compressionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::onCompressionChanged);
    connect(m_dwaQuality, &QSlider::valueChanged, this, [this](int v) {
        m_dwaLabel->setText(tr("DWAA 质量：%1").arg(v));
        setSettingsValue2("mattebox/export/dwa_quality", v);
    });
    connect(chooseDirButton, &ActionButton::clicked, this,
            &ExportPage::onChooseDirClicked);
    connect(m_exportButton, &ActionButton::clicked, this, &ExportPage::onExportClicked);
    connect(m_openFolderButton, &ActionButton::clicked, this,
            &ExportPage::onOpenFolderClicked);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &ExportPage::onBridgeRequestFinished);
    loadParams();
    // 参数改了就存：页面切换会销毁本页。
    connect(m_formatCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::saveParams);
    connect(m_bitDepthCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::saveParams);
    connect(m_compressionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::saveParams);
    connect(m_fpsSpin, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &ExportPage::saveParams);
    connect(m_prefixEdit, &QLineEdit::textChanged, this, &ExportPage::saveParams);
    connect(m_outDirEdit, &QLineEdit::textChanged, this, &ExportPage::saveParams);
    connect(m_fgCheck, &QCheckBox::toggled, this, &ExportPage::saveParams);
    connect(m_alphaCheck, &QCheckBox::toggled, this, &ExportPage::saveParams);
    connect(m_previewCheck, &QCheckBox::toggled, this, &ExportPage::saveParams);
    refreshCompressions();
    onFormatChanged(m_formatCombo->currentIndex());
}

void ExportPage::loadParams() {
    const QString format = settingsValue2("mattebox/export/format", "png_sequence").toString();
    const int idx = m_formatCombo->findData(format);
    m_formatCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    const QString depth = settingsValue2("mattebox/export/exr_bit_depth", "16f").toString();
    m_bitDepthCombo->setCurrentIndex(depth == QStringLiteral("32f") ? 1 : 0);
    m_dwaQuality->setValue(settingsValue2("mattebox/export/dwa_quality", 45).toInt());
    m_fpsSpin->setValue(settingsValue2("mattebox/export/fps", 25).toInt());
    m_prefixEdit->setText(settingsValue2("mattebox/export/prefix", "clip").toString());
    m_outDirEdit->setText(settingsValue2("mattebox/export/out_dir", "").toString());
    m_fgCheck->setChecked(settingsValue2("mattebox/export/export_fg", true).toBool());
    m_alphaCheck->setChecked(settingsValue2("mattebox/export/export_alpha", true).toBool());
    m_previewCheck->setChecked(settingsValue2("mattebox/export/preview_mp4", false).toBool());
}

void ExportPage::saveParams() {
    setSettingsValue2("mattebox/export/format", m_formatCombo->currentData().toString());
    setSettingsValue2("mattebox/export/exr_bit_depth", m_bitDepthCombo->currentData().toString());
    // 压缩下拉是异步从桥里读的：没读回来之前 currentData 是空的，
    // 别把空字符串存进去盖掉上次选的 ZIP。
    const QString compression = m_compressionCombo->currentData().toString();
    if (!compression.isEmpty()) {
        setSettingsValue2("mattebox/export/exr_compression", compression);
    }
    setSettingsValue2("mattebox/export/dwa_quality", m_dwaQuality->value());
    setSettingsValue2("mattebox/export/fps", m_fpsSpin->value());
    setSettingsValue2("mattebox/export/prefix", m_prefixEdit->text());
    setSettingsValue2("mattebox/export/out_dir", m_outDirEdit->text());
    setSettingsValue2("mattebox/export/export_fg", m_fgCheck->isChecked());
    setSettingsValue2("mattebox/export/export_alpha", m_alphaCheck->isChecked());
    setSettingsValue2("mattebox/export/preview_mp4", m_previewCheck->isChecked());
}

void ExportPage::refreshCompressions() {
    if (m_pendingRequest != -1) {
        return;
    }
    m_pendingAction = QStringLiteral("loadCompressions");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("listExrCompressions"), {});
}

void ExportPage::onFormatChanged(int index) {
    Q_UNUSED(index)
    const QString format = m_formatCombo->currentData().toString();
    const bool isExr = format == QStringLiteral("exr_sequence");
    m_bitDepthCombo->setEnabled(isExr);
    m_compressionCombo->setEnabled(isExr);
    m_dwaQuality->setEnabled(isExr);
    // EXR 是前景+alpha 合成的一个文件、ProRes 必须两路都有：缺一边写不出来，
    // 以前勾选框照常能取消，桥却永远两路都导。现在直接锁死两路都勾。
    const bool needsBoth = format != QStringLiteral("png_sequence");
    m_fgCheck->setChecked(true);
    m_alphaCheck->setChecked(true);
    m_fgCheck->setEnabled(!needsBoth);
    m_alphaCheck->setEnabled(!needsBoth);
    const QString bothTip = tr("这个格式必须同时有前景和 alpha 才能导，改不了。只想导一边请换 PNG 序列。");
    m_fgCheck->setToolTip(needsBoth ? bothTip : tr("导出前景序列。"));
    m_alphaCheck->setToolTip(needsBoth ? bothTip : tr("导出 alpha 序列。"));
    onCompressionChanged(m_compressionCombo->currentIndex());
}

void ExportPage::onCompressionChanged(int index) {
    Q_UNUSED(index)
    const QString compression = m_compressionCombo->currentData().toString();
    const bool isDwa = compression == QStringLiteral("DWAA") ||
                       compression == QStringLiteral("DWAB");
    m_dwaQuality->setEnabled(isDwa && m_formatCombo->currentData().toString() ==
                                          QStringLiteral("exr_sequence"));
    if (isDwa) {
        m_dwaLabel->setText(tr("DWAA 质量：%1（有损，数字越小画质越好）")
                                .arg(m_dwaQuality->value()));
    }
}

void ExportPage::onChooseDirClicked() {
    const QString dir = QFileDialog::getExistingDirectory(this, tr("选择输出目录"),
                                                          m_outDirEdit->text());
    if (!dir.isEmpty()) {
        m_outDirEdit->setText(dir);
    }
}

void ExportPage::onExportClicked() {
    if (m_pendingRequest != -1) {
        return;
    }
    if (m_project->fgPattern.isEmpty() || m_project->alphaPattern.isEmpty()) {
        m_statusLabel->setText(tr("先跑完抠像，再来导出"));
        return;
    }
    saveParams();
    QJsonObject params;
    params[QStringLiteral("format")] = m_formatCombo->currentData().toString();
    params[QStringLiteral("fg_pattern")] = m_project->fgPattern;
    params[QStringLiteral("alpha_pattern")] = m_project->alphaPattern;
    params[QStringLiteral("out_dir")] =
        m_outDirEdit->text().isEmpty() ? m_project->outDir : m_outDirEdit->text();
    params[QStringLiteral("prefix")] = m_prefixEdit->text().isEmpty()
                                           ? m_project->prefix
                                           : m_prefixEdit->text();
    params[QStringLiteral("fps")] = m_fpsSpin->value();
    params[QStringLiteral("exr_bit_depth")] = m_bitDepthCombo->currentData().toString();
    params[QStringLiteral("exr_compression")] = m_compressionCombo->currentData().toString();
    params[QStringLiteral("dwa_quality")] = m_dwaQuality->value();
    // 前景/alpha 勾选和 MP4 预览以前收了但没发给桥，桥永远两路都导、
    // 预览永远不出。现在一起发过去。
    params[QStringLiteral("export_fg")] = m_fgCheck->isChecked();
    params[QStringLiteral("export_alpha")] = m_alphaCheck->isChecked();
    params[QStringLiteral("preview_mp4")] = m_previewCheck->isChecked();
    m_pendingAction = QStringLiteral("export");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("export"), params, 600000);
    if (m_pendingRequest != -1) {
        setBusy(true);
    }
}

void ExportPage::onOpenFolderClicked() {
    const QString dir = m_outDirEdit->text().isEmpty() ? m_project->outDir
                                                       : m_outDirEdit->text();
    if (!QDir(dir).exists()) {
        m_statusLabel->setText(tr("输出目录还不存在：%1，先导出一次").arg(dir));
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void ExportPage::setBusy(bool busy) {
    m_exportButton->setEnabled(!busy);
    m_statusLabel->setText(busy ? tr("正在导出…") : tr("就绪"));
}

void ExportPage::onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload) {
    if (id != m_pendingRequest) {
        return;
    }
    m_pendingRequest = -1;
    setBusy(false);
    if (m_pendingAction == QStringLiteral("loadCompressions")) {
        if (ok) {
            const QJsonArray list = payload.value(QStringLiteral("compressions")).toArray();
            const QString saved = settingsValue2("mattebox/export/exr_compression",
                                                 "ZIP").toString();
            for (const QJsonValue &v : list) {
                const QJsonObject c = v.toObject();
                m_compressionCombo->addItem(
                    QStringLiteral("%1（%2）")
                        .arg(c.value(QStringLiteral("id")).toString(),
                             c.value(QStringLiteral("remark")).toString()),
                    c.value(QStringLiteral("id")).toString());
                if (c.value(QStringLiteral("id")).toString() == saved) {
                    m_compressionCombo->setCurrentIndex(m_compressionCombo->count() - 1);
                }
            }
            onCompressionChanged(m_compressionCombo->currentIndex());
        } else {
            m_compressionCombo->addItem(tr("ZIP（无损，最常用）"), QStringLiteral("ZIP"));
        }
        return;
    }
    if (!ok) {
        m_outputView->setMarkdownText(bridgeErrorText2(payload));
        m_statusLabel->setText(tr("导出失败"));
        return;
    }
    const QJsonArray files = payload.value(QStringLiteral("files")).toArray();
    const QString outDir = m_outDirEdit->text().isEmpty() ? m_project->outDir
                                                          : m_outDirEdit->text();
    QString out = tr("导出完成：%1 帧。\n\n").arg(payload.value(QStringLiteral("frames")).toInt());
    if (!files.isEmpty()) {
        out += tr("第一个文件：%1\n").arg(files.first().toString());
        out += tr("输出目录：%1\n\n").arg(outDir);
    }
    const QString preview = payload.value(QStringLiteral("preview_mp4")).toString();
    if (!preview.isEmpty()) {
        out += tr("合成预览视频：%1（只看效果，不当正式输出）\n\n").arg(preview);
    }
    out += tr("Resolve 里：把 MOV/序列放到 V2，背景放 V1。\nNuke 里：Read 前景序列 + Read alpha 序列 → Shuffle → Merge over 背景。");
    m_outputView->setMarkdownText(out);
    m_statusLabel->setText(tr("导出完成"));
}
