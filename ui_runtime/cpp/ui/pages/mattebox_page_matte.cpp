// 抠像页实现：MatAnyone2 时间抠像。

#include "mattebox_page_matte.h"

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../controls/action_button.h"
#include "../controls/markdown_view.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include "../controls/task_progress.h"
#include <QKeySequence>
#include <QScrollArea>
#include <QShortcut>
#include <QSpinBox>
#include <QtMath>
#include <QVBoxLayout>

// ------------------------------------------------------------------ 抠像页
MattePage::MattePage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                     QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project) {
    m_presetCombo = new QComboBox(this);
    m_presetCombo->addItem(tr("1080p 画质（默认推荐）"), QStringLiteral("1080p_quality"));
    m_presetCombo->addItem(tr("1080p 快速"), QStringLiteral("1080p_fast"));
    m_presetCombo->addItem(tr("4K 代理"), QStringLiteral("4k_proxy"));
    m_presetCombo->addItem(tr("存档"), QStringLiteral("archive"));
    m_presetCombo->setToolTip(tr("预设：一键套一组参数，套完还能再单项改。"));
    m_modelCombo = new QComboBox(this);
    // B-L4：以前 tooltip 说“RVM 是商用安全备选”——RVM 是 Phase 2 未接通，
    // 本版只能用 MatAnyone / MatAnyone 2，别让用户以为 RVM 能当备选。
    m_modelCombo->setToolTip(tr("模型：本版只能用 MatAnyone / MatAnyone 2（RVM 是 Phase 2 未接通）。"));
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
    m_maxSizeCombo->setToolTip(tr("处理尺寸（max-size）：短边超过这个值就降采样。1080p 默认 1080，4K 代理 1280；显存不够降到 720。"));
    m_memoryFrames = new QSpinBox(this);
    m_memoryFrames->setRange(1, 32);
    m_memoryFrames->setToolTip(tr("短期记忆帧数（memory frames）：越多时间越稳、显存越大。默认 8。Phase 2 接入，本版先置灰。"));
    m_memoryFrames->setEnabled(false);
    // 标签只留中文：带英文括号的长标签在 280 像素卡片里会被裁掉
    // （截图里只剩“long-term mem”几个字），英文放 tooltip 里。
    m_longTerm = new QCheckBox(tr("长期记忆"), this);
    m_longTerm->setToolTip(tr("长期记忆（long-term memory）：长镜头开，短镜头可关。默认开。Phase 2 接入，本版先置灰。"));
    m_longTerm->setEnabled(false);
    m_anchorEvery = new QSpinBox(this);
    m_anchorEvery->setRange(0, 240);
    m_anchorEvery->setToolTip(tr("锚点间隔（帧）：长镜头每 N 帧加一个锚点帧，前后双向传。默认 48；0 表示只用第 0 帧。Phase 2 接入，本版先置灰。"));
    m_anchorEvery->setEnabled(false);
    m_temporalSmooth = new QCheckBox(tr("时间平滑"), this);
    m_temporalSmooth->setToolTip(tr("时间平滑（temporal smooth）：平掉逐帧闪烁。默认开。"));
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
    // 控制门禁：进度条归 TaskProgress 管，页面不准自己建原生进度条。
    m_progress = new TaskProgress(this);
    m_progress->setProgress(0, 100);
    m_outputView = new MarkdownView(this);
    m_outputView->setMarkdownText(tr("还没跑抠像。先在粗选页跟踪出第一帧 mask，再点“开始抠像”。"));
    m_statusLabel = new QLabel(tr("就绪"), this);

    auto *mainLayout = new QHBoxLayout(this);
    mainLayout->setContentsMargins(8, 8, 8, 8);
    mainLayout->setSpacing(8);
    auto *centre = new QVBoxLayout();
    centre->setSpacing(6);
    auto *right = new QVBoxLayout();
    right->setSpacing(8);

    auto *toolbar = new QHBoxLayout();
    m_matteButton = PageShared::makeButton(nullptr, tr("开始抠像（Ctrl+R）"),
                                tr("用第一帧 mask 跑 MatAnyone 2，全片出软 alpha。"), true, this);
    toolbar->addWidget(m_matteButton);
    // 停止 + 导出日志：以前这里是置灰的“取消”按钮（Phase 2 占位），
    // CC 2026-12-10 决定加真实停止按钮，由 MatteTaskBar 接替。
    toolbar->addWidget(new MatteTaskBar(m_bridge, QStringLiteral("matte"),
                                        m_statusLabel, this));
    toolbar->addStretch();
    centre->addLayout(toolbar);

    // 中间大画面：默认 A/B 擦除（左边 A 原片、右边 B 结果，拖竖线对比）。
    m_viewer = new PageShared::CompareViewer(this);
    m_viewer->setToolTip(tr("大画面：左边 A 原片，右边 B 结果。上面切单窗口 / 双窗口 / A/B对比 / 擦除，"
                            "再切原片 / 前景 / Alpha / 合成看 B 显示什么。"));
    centre->addWidget(m_viewer, 1);
    m_timeline = new PageShared::TimelineBar(this);
    centre->addWidget(m_timeline);
    centre->addWidget(m_progress);
    centre->addWidget(m_outputView);
    centre->addWidget(m_statusLabel);

    // 右边参数面板（约 280 像素）：按功能分卡片，一张卡一件事。
    QVBoxLayout *modelCard = nullptr;
    auto *modelCardBox = PageShared::makeParamCard(tr("模型"), this, &modelCard);
    modelCard->addLayout(PageShared::labeledRow(tr("预设"), m_presetCombo,
                                  tr("预设：一键套一组参数，套完还能再单项改。")));
    modelCard->addLayout(PageShared::labeledRow(tr("模型"), m_modelCombo,
                                  tr("模型：本版只能用 MatAnyone / MatAnyone 2（RVM 是 Phase 2 未接通）。")));
    // 没装模型时不列假条目，只显示这行提示（CC 2026-12-10 确认：
    // 下拉只列已下载的模型）。
    ActionButton *hintButton = nullptr;
    m_modelHint = PageShared::makeModelHint(this, &hintButton);
    connect(hintButton, &ActionButton::clicked, this,
            [this] { emit openModelManagerRequested(); });
    modelCard->addWidget(m_modelHint);
    right->addWidget(modelCardBox);

    QVBoxLayout *processCard = nullptr;
    auto *processCardBox = PageShared::makeParamCard(tr("处理"), this, &processCard);
    processCard->addLayout(PageShared::labeledRow(tr("预热帧数（warmup）"), m_warmup,
                                  tr("预热帧数（warmup）：首帧重复跑的次数。默认 10；首帧不稳调大。范围 0-30。")));
    processCard->addLayout(PageShared::labeledRow(tr("腐蚀（erode）"), m_erode,
                                  tr("腐蚀（erode）：把 mask 往里缩的像素数。默认 10；头发在 mask 里面就调大。范围 0-30。")));
    processCard->addLayout(PageShared::labeledRow(tr("膨胀（dilate）"), m_dilate,
                                  tr("膨胀（dilate）：把 mask 往外扩的像素数。默认 10；边缘丢了就调大。范围 0-30。")));
    processCard->addLayout(PageShared::labeledRow(tr("处理尺寸（max-size）"), m_maxSizeCombo,
                                  tr("处理尺寸（max-size）：短边超过这个值就降采样。1080p 默认 1080，4K 代理 1280；显存不够降到 720。")));
    right->addWidget(processCardBox);

    QVBoxLayout *timeCard = nullptr;
    auto *timeCardBox = PageShared::makeParamCard(tr("时间记忆"), this, &timeCard);
    timeCard->addLayout(PageShared::labeledRow(tr("短期记忆帧数"), m_memoryFrames,
                                  tr("短期记忆帧数（memory frames）：越多时间越稳、显存越大。默认 8。范围 1-32。")));
    // 两个复选框各占一行：并排时两个长英文括号标签加起来超 280 像素，
    // 后一个会被卡片裁掉（粗选页同款问题）。
    timeCard->addWidget(m_longTerm);
    timeCard->addWidget(m_temporalSmooth);
    timeCard->addLayout(PageShared::labeledRow(tr("锚点间隔（帧）"), m_anchorEvery,
                                  tr("锚点间隔（帧）：长镜头每 N 帧加一个锚点帧，前后双向传。默认 48；0 表示只用第 0 帧。")));
    timeCard->addLayout(PageShared::labeledRow(tr("平滑强度"), m_smoothStrength,
                                  tr("平滑强度：0-1，默认 0.55；越大越稳，越大越糊。")));
    timeCard->addLayout(PageShared::labeledRow(tr("去闪烁半径"), m_deflicker,
                                  tr("去闪烁半径：0 关，1 是 3 帧中值，2 是 5 帧。默认 1。")));
    right->addWidget(timeCardBox);

    QVBoxLayout *previewCard = nullptr;
    auto *previewCardBox = PageShared::makeParamCard(tr("预览"), this, &previewCard);
    previewCard->addLayout(PageShared::labeledRow(tr("预览模式"), m_previewCombo,
                                  tr("预览模式：合成 / 前景 / alpha。检查头发先看 alpha。")));
    right->addWidget(previewCardBox);
    right->addStretch();

    auto *rightScroll = new QScrollArea(this);
    rightScroll->setFrameShape(QFrame::NoFrame);
    rightScroll->setWidgetResizable(true);
    rightScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *rightBody = new QWidget(this);
    rightBody->setLayout(right);
    rightScroll->setWidget(rightBody);
    rightScroll->setFixedWidth(280);

    mainLayout->addLayout(centre, 3);
    mainLayout->addWidget(rightScroll);

    connect(m_presetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MattePage::onPresetChanged);
    connect(m_matteButton, &ActionButton::clicked, this, &MattePage::onMatteClicked);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &MattePage::onBridgeRequestFinished);
    connect(m_bridge, &MatteboxBridgeClient::bridgeEvent, this,
            &MattePage::onBridgeEvent);
    connect(m_viewer, &PageShared::CompareViewer::viewChanged, this,
            &MattePage::onViewChanged);
    connect(m_timeline, &PageShared::TimelineBar::frameChanged, this,
            &MattePage::onTimelineFrameChanged);
    auto *shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+R")), this);
    connect(shortcut, &QShortcut::activated, this, &MattePage::onMatteClicked);
    loadParams();
    // B7：预设从桥的 getDefaults 读（loadModels 回来后接着问），
    // 别在界面里另写一份硬编码，否则两边迟早漂移。
    // 注意 preset 选择本身也要保存/还原（以前 saveParams/loadParams
    // 里根本没有 preset，重启就回到默认）。
    {
        const QString savedPreset = PageShared::settingsValue("mattebox/matte/preset",
                                                   "1080p_quality").toString();
        const int idx = m_presetCombo->findData(savedPreset);
        if (idx >= 0) {
            m_presetCombo->setCurrentIndex(idx);
        }
    }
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
    // 时间轴按工程里的帧数/帧文件夹建；切页回来页面重建，这里重建一次。
    m_timeline->setFrames(m_project->frames, m_project->frameDir, m_project->fps);
    updateResultPreview();
    refreshModels();
}

void MattePage::onViewChanged(int index) {
    Q_UNUSED(index)
    updateResultPreview();
}

void MattePage::onTimelineFrameChanged(int frame) {
    Q_UNUSED(frame)
    updateResultPreview();
}

void MattePage::updateResultPreview() {
    const int frame = m_timeline ? m_timeline->frame() : 0;
    auto source = QPixmap();
    if (!m_project->frameDir.isEmpty()) {
        source = QPixmap(QDir(m_project->frameDir)
                             .filePath(QStringLiteral("frame_%04d.png").arg(frame)));
    }
    if (source.isNull() && !m_project->firstFramePath.isEmpty()) {
        source = QPixmap(m_project->firstFramePath);
    }
    if (!source.isNull()) {
        m_viewer->setSourceImage(source.scaled(960, 540, Qt::KeepAspectRatio,
                                               Qt::SmoothTransformation));
        m_viewer->setImageSize(source.size());
    }
    // B 显示什么由视图切换定；没跑出结果时 B 留空，查看器显示“还没有结果”，不画假图。
    const int view = m_viewer->viewMode();
    auto patternPixmap = [frame](const QString &pattern) {
        if (pattern.isEmpty() || !pattern.contains(QStringLiteral("%04d"))) {
            return QPixmap();
        }
        // 注意：QString::arg() 只认 %1 这类占位，不认 %04d；
        // 这里直接把 %04d 换成补零的帧号，别用 .arg(frame)。
        QString path = pattern;
        path.replace(QStringLiteral("%04d"),
                     QStringLiteral("%1").arg(frame, 4, 10, QLatin1Char('0')));
        return QPixmap(path);
    };
    if (view == 0) {
        m_viewer->setResultImage(source, tr("原片"));
    } else if (view == 1) {
        m_viewer->setResultImage(patternPixmap(m_project->fgPattern), tr("前景"));
    } else if (view == 2) {
        m_viewer->setResultImage(patternPixmap(m_project->alphaPattern), tr("Alpha"));
    } else {
        // 合成：没有背景图，前景序列本身带 alpha 通道，画在深色底上就是合成效果。
        m_viewer->setResultImage(patternPixmap(m_project->fgPattern), tr("合成"));
    }
}

void MattePage::loadParams() {
    m_warmup->setValue(PageShared::settingsValue("mattebox/matte/warmup", 10).toInt());
    m_erode->setValue(PageShared::settingsValue("mattebox/matte/erode", 10).toInt());
    m_dilate->setValue(PageShared::settingsValue("mattebox/matte/dilate", 10).toInt());
    m_memoryFrames->setValue(PageShared::settingsValue("mattebox/matte/memory_frames", 8).toInt());
    m_longTerm->setChecked(PageShared::settingsValue("mattebox/matte/long_term", true).toBool());
    m_anchorEvery->setValue(PageShared::settingsValue("mattebox/matte/anchor_every", 48).toInt());
    m_temporalSmooth->setChecked(PageShared::settingsValue("mattebox/matte/temporal_smooth", true).toBool());
    m_smoothStrength->setValue(PageShared::settingsValue("mattebox/matte/smooth_strength", 0.55).toDouble());
    m_deflicker->setValue(PageShared::settingsValue("mattebox/matte/deflicker", 1).toInt());
    const int maxSize = PageShared::settingsValue("mattebox/matte/max_size", 1080).toInt();
    const int idx = m_maxSizeCombo->findData(maxSize);
    m_maxSizeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
}

void MattePage::saveParams() {
    PageShared::setSettingsValue("mattebox/matte/warmup", m_warmup->value());
    PageShared::setSettingsValue("mattebox/matte/erode", m_erode->value());
    PageShared::setSettingsValue("mattebox/matte/dilate", m_dilate->value());
    PageShared::setSettingsValue("mattebox/matte/memory_frames", m_memoryFrames->value());
    PageShared::setSettingsValue("mattebox/matte/long_term", m_longTerm->isChecked());
    PageShared::setSettingsValue("mattebox/matte/anchor_every", m_anchorEvery->value());
    PageShared::setSettingsValue("mattebox/matte/temporal_smooth", m_temporalSmooth->isChecked());
    PageShared::setSettingsValue("mattebox/matte/smooth_strength", m_smoothStrength->value());
    PageShared::setSettingsValue("mattebox/matte/deflicker", m_deflicker->value());
    PageShared::setSettingsValue("mattebox/matte/max_size", m_maxSizeCombo->currentData().toInt());
    // 模型下拉是异步从桥里读的：没读回来之前 currentData 是空的，
    // 别把空字符串存进去盖掉上次选的模型。
    const QString model = m_modelCombo->currentData().toString();
    if (!model.isEmpty()) {
        PageShared::setSettingsValue("mattebox/matte/model", model);
    }
}

void MattePage::refreshModels() {
    if (m_pendingRequest != -1) {
        return;
    }
    PageShared::sendWithRetry(this, [this] {
        if (m_pendingRequest != -1 || !m_bridge->isRunning()) {
            return 0;  // 有别的请求在跑，或桥没起来：别发也别重试
        }
        m_pendingAction = QStringLiteral("loadModels");
        m_pendingRequest = m_bridge->sendRequest(QStringLiteral("getModelStatus"), {});
        return m_pendingRequest;
    });
}

void MattePage::loadPresets() {
    if (m_pendingRequest != -1) {
        return;
    }
    PageShared::sendWithRetry(this, [this] {
        if (m_pendingRequest != -1 || !m_bridge->isRunning()) {
            return 0;
        }
        m_pendingAction = QStringLiteral("loadPresets");
        m_pendingRequest = m_bridge->sendRequest(QStringLiteral("getDefaults"), {});
        return m_pendingRequest;
    });
}

void MattePage::applyPreset(const QJsonObject &preset) {
    const QJsonObject params = preset.value(QStringLiteral("params")).toObject();
    const QJsonObject matte = params.value(QStringLiteral("matanyone2")).toObject();
    if (matte.contains(QStringLiteral("max_size"))) {
        const int idx = m_maxSizeCombo->findData(matte.value(QStringLiteral("max_size")).toInt());
        if (idx >= 0) {
            m_maxSizeCombo->setCurrentIndex(idx);
        }
    }
    if (matte.contains(QStringLiteral("warmup"))) {
        m_warmup->setValue(matte.value(QStringLiteral("warmup")).toInt());
    }
    // 导出那部分参数在导出页：存在 settings 里，导出页打开时读。
    // “存档”预设只改导出格式（EXR 16f + PIZ），不动抠像参数。
    const QJsonObject exp = params.value(QStringLiteral("export")).toObject();
    if (exp.contains(QStringLiteral("format"))) {
        PageShared::setSettingsValue("mattebox/export/format",
                          exp.value(QStringLiteral("format")).toString());
    }
    if (exp.contains(QStringLiteral("exr_compression"))) {
        PageShared::setSettingsValue("mattebox/export/exr_compression",
                          exp.value(QStringLiteral("exr_compression")).toString());
    }
    if (exp.contains(QStringLiteral("exr_bit_depth"))) {
        PageShared::setSettingsValue("mattebox/export/exr_bit_depth",
                          exp.value(QStringLiteral("exr_bit_depth")).toString());
    }
    saveParams();
    m_statusLabel->setText(tr("已套用预设：%1（%2）")
                               .arg(preset.value(QStringLiteral("name")).toString(),
                                    preset.value(QStringLiteral("remark")).toString()));
}

void MattePage::onPresetChanged(int index) {
    Q_UNUSED(index)
    const QString presetId = m_presetCombo->currentData().toString();
    PageShared::setSettingsValue("mattebox/matte/preset", presetId);
    if (m_presets.isEmpty()) {
        // 预设还没从桥读回来：别按界面里写死的旧值套，先提示，
        // loadModels 回来后 loadPresets 会补读一次。
        m_statusLabel->setText(tr("预设还没读到，等一下再选一次"));
        return;
    }
    for (const QJsonValue &v : m_presets) {
        const QJsonObject p = v.toObject();
        if (p.value(QStringLiteral("id")).toString() == presetId) {
            applyPreset(p);
            return;
        }
    }
    m_statusLabel->setText(tr("没找到这个预设：%1").arg(presetId));
}

void MattePage::onBridgeEvent(const QString &name, const QJsonObject &data) {
    // B8：以前进度条全程 0%，跑完跳 100%——桥的 taskProgress 事件
    // 只存在于 docstring 里，没人发也没人接。现在桥在 runner 的
    // PROGRESS 行里实时发事件，这里接住更新进度条和状态。
    // MatAnyone2 是黑盒，只能发开始/结束（0% 和 100%），SAM2 能逐帧报。
    if (name != QStringLiteral("taskProgress")) {
        return;
    }
    if (m_pendingAction != QStringLiteral("matte") || m_pendingRequest == -1) {
        return;
    }
    const double percent = data.value(QStringLiteral("percent")).toDouble(-1);
    const int frame = data.value(QStringLiteral("frame")).toInt(0);
    const int total = data.value(QStringLiteral("total")).toInt(0);
    if (percent >= 0) {
        m_progress->setProgress(qBound(0, static_cast<int>(percent), 100), 100);
    }
    if (total > 1) {
        m_statusLabel->setText(tr("正在抠像…第 %1 / %2 帧").arg(frame).arg(total));
    } else {
        m_statusLabel->setText(tr("正在抠像…（时间比较长，别关窗口）"));
    }
}

void MattePage::onMatteClicked() {
    if (m_pendingRequest != -1) {
        return;
    }
    if (m_project->videoPath.isEmpty() || m_project->maskPath.isEmpty()) {
        m_statusLabel->setText(tr("先在粗选页跟踪出第一帧 mask，再来抠像"));
        MatteBoxErrorLog::record(QStringLiteral("matte"), tr("开始抠像"),
                                 QStringLiteral("NO_MASK"),
                                 tr("先在粗选页跟踪出第一帧 mask，再来抠像。"));
        return;
    }
    // B-M8：模型列表还没读回来就点开始，以前发空模型名给桥，
    // 桥报 MODEL_UNKNOWN（空名字）。现在先提示。
    if (m_modelCombo->currentData().toString().isEmpty()) {
        m_statusLabel->setText(tr("模型列表还没读到，等一下再点开始抠像"));
        return;
    }
    saveParams();
    // B-L2：新一轮开始进度条归零——以前上一轮的 100% 一直留着，
    // 新一轮开始还显示 100%，用户以为已经跑完了。
    m_progress->setProgress(0, 100);
    QJsonObject params;
    params[QStringLiteral("window")] = QStringLiteral("抠像");
    params[QStringLiteral("video")] = m_project->videoPath;
    params[QStringLiteral("mask")] = m_project->maskPath;
    // R13-2：导入截了范围时，桥要用帧文件夹拼一段临时视频喂抠像
    // （原片 + 截取段第一帧 mask 会错位）。整段导入时桥仍用原片。
    params[QStringLiteral("frame_dir")] = m_project->frameDir;
    params[QStringLiteral("fps")] = m_project->fps;
    params[QStringLiteral("start_frame")] = m_project->startFrame;
    params[QStringLiteral("end_frame")] = m_project->endFrame;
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
    if (m_pendingAction == QStringLiteral("loadPresets")) {
        if (ok) {
            m_presets = payload.value(QStringLiteral("presets")).toArray();
            // 预设读回来了：把当前选中的预设按桥的版本再套一遍，
            // 别让界面上还留着上次硬编码套出来的旧值。
            onPresetChanged(m_presetCombo->currentIndex());
        } else {
            MatteBoxErrorLog::recordError(QStringLiteral("matte"),
                                         tr("读预设"), payload);
            m_statusLabel->setText(tr("预设没读到：%1").arg(PageShared::bridgeErrorText(payload)));
        }
        return;
    }
    if (m_pendingAction == QStringLiteral("loadModels")) {
        if (!ok) {
            MatteBoxErrorLog::recordError(QStringLiteral("matte"),
                                         tr("读模型列表"), payload);
        }
        if (ok) {
            const QJsonArray models = payload.value(QStringLiteral("models")).toArray();
            const QString saved = PageShared::settingsValue("mattebox/matte/model",
                                                 "matanyone2").toString();
            // CC 2026-12-10 确认：下拉只列已下载的模型（fillInstalledModels
            // 会把没装的、跑不了的全过滤掉）。一个都没装时显示提示行，
            // 而不是把“（未下载）”的条目列出来当可选。
            const int installedCount = PageShared::fillInstalledModels(
                m_modelCombo, models, QStringLiteral("matanyone2"), saved);
            m_modelHint->setVisible(installedCount == 0);
            m_matteButton->setEnabled(installedCount > 0);
            // 模型读回来了，接着问桥要预设（getDefaults）：预设不能在
            // 界面里硬编码，见 loadPresets。
            loadPresets();
        }
        return;
    }
    if (!ok) {
        if (payload.value(QStringLiteral("code")).toString() ==
            QStringLiteral("TASK_STOPPED")) {
            // 用户点的停止：不算失败，半成品信息在桥回的消息里。
            m_outputView->setMarkdownText(PageShared::bridgeErrorText(payload));
            m_statusLabel->setText(tr("已停止：抠像没跑完，半成品不完整"));
            return;
        }
        MatteBoxErrorLog::recordError(QStringLiteral("matte"),
                                      tr("开始抠像"), payload);
        m_outputView->setMarkdownText(PageShared::bridgeErrorText(payload));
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
    m_progress->setProgress(100, 100);
    m_outputView->setMarkdownText(tr("抠像完成：前景 %1 帧，alpha %2 帧。\n\n去精修页看有问题的帧，或去导出页出序列。")
                                      .arg(fg.size())
                                      .arg(alpha.size()));
    m_statusLabel->setText(tr("抠像完成"));
    updateResultPreview();
}

