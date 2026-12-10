// MatteBox 抠像/精修/导出页实现（第二部分，见 mattebox_pages.cpp 前半部分）。
// 单独一个文件是为了让每个手写文件保持在 1500 行以内（模板规矩）。
// 注意：这个文件和 mattebox_pages.cpp 编译进同一个目标，共享头文件里的类。

#include "mattebox_pages.h"

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../../runtime/runtime_paths.h"
#include "../controls/action_button.h"
#include "../controls/markdown_view.h"
#include "mattebox_task_bar.h"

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
#include <QShowEvent>
#include <QSlider>
#include <QSpinBox>
#include <QtMath>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>
#include <memory>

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

// 桥一次只等一个请求：正忙时 sendRequest 返回 -1（界面会弹提示）。
// 页面刚打开就问模型列表/压缩列表时，容易撞上主窗口启动时的 listModules，
// 直接放弃的话下拉一直是空的。500ms 后重试，最多 10 次（5 秒）；
// 再不行就不重试了——切页回来会重建页面、重新问一次。
// trySend 返回请求 id：-1 表示桥忙要重试，0 表示现在别发也别重试，
// 正数表示发出去了。weak_ptr 打破 lambda 的自引用，别留循环引用。
void sendWithRetry2(QWidget *owner, const std::function<int()> &trySend) {
    if (trySend() != -1) {
        return;
    }
    auto attempts = std::make_shared<int>(1);
    auto retry = std::make_shared<std::function<void()>>();
    std::weak_ptr<std::function<void()>> weak = retry;
    *retry = [owner, trySend, attempts, weak] {
        if (*attempts >= 10) {
            return;
        }
        ++(*attempts);
        if (trySend() == -1) {
            if (auto fn = weak.lock()) {
                QTimer::singleShot(500, owner, *fn);
            }
        }
    };
    QTimer::singleShot(500, owner, *retry);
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
    m_maxSizeCombo->setToolTip(tr("处理尺寸（max-size）：短边超过这个值就降采样。1080p 默认 1080，4K 代理 1280；显存不够降到 720。"));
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
    toolbar->addWidget(m_matteButton);
    // 停止 + 导出日志：以前这里是置灰的“取消”按钮（Phase 2 占位），
    // CC 2026-12-10 决定加真实停止按钮，由 MatteTaskBar 接替。
    toolbar->addWidget(new MatteTaskBar(m_bridge, QStringLiteral("matte"),
                                        m_statusLabel, this));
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
    layout->addLayout(labeledRow2(tr("处理尺寸（max-size）"), m_maxSizeCombo,
                                  tr("处理尺寸（max-size）：短边超过这个值就降采样。1080p 默认 1080，4K 代理 1280；显存不够降到 720。")));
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
    connect(m_bridge, &MatteboxBridgeClient::bridgeEvent, this,
            &MattePage::onBridgeEvent);
    auto *shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+R")), this);
    connect(shortcut, &QShortcut::activated, this, &MattePage::onMatteClicked);
    loadParams();
    // B7：预设从桥的 getDefaults 读（loadModels 回来后接着问），
    // 别在界面里另写一份硬编码，否则两边迟早漂移。
    // 注意 preset 选择本身也要保存/还原（以前 saveParams/loadParams
    // 里根本没有 preset，重启就回到默认）。
    {
        const QString savedPreset = settingsValue2("mattebox/matte/preset",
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
    sendWithRetry2(this, [this] {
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
    sendWithRetry2(this, [this] {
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
        setSettingsValue2("mattebox/export/format",
                          exp.value(QStringLiteral("format")).toString());
    }
    if (exp.contains(QStringLiteral("exr_compression"))) {
        setSettingsValue2("mattebox/export/exr_compression",
                          exp.value(QStringLiteral("exr_compression")).toString());
    }
    if (exp.contains(QStringLiteral("exr_bit_depth"))) {
        setSettingsValue2("mattebox/export/exr_bit_depth",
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
    setSettingsValue2("mattebox/matte/preset", presetId);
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
        m_progress->setValue(qBound(0, static_cast<int>(percent), 100));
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
    saveParams();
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
            m_statusLabel->setText(tr("预设没读到：%1").arg(bridgeErrorText2(payload)));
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
            m_outputView->setMarkdownText(bridgeErrorText2(payload));
            m_statusLabel->setText(tr("已停止：抠像没跑完，半成品不完整"));
            return;
        }
        MatteBoxErrorLog::recordError(QStringLiteral("matte"),
                                      tr("开始抠像"), payload);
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

    // 状态 label 要先建：任务栏（停止 + 导出日志）要往它上面写字。
    m_statusLabel = new QLabel(tr("就绪：只修有问题的关键帧"), this);
    auto *toolbar = new QHBoxLayout();
    m_refineButton = makeButton2(nullptr, tr("对这帧精修"),
                                 tr("用 ViTMatte 精修选中的关键帧。"), true, this);
    m_undoButton = makeButton2(nullptr, tr("撤销"),
                               tr("把这帧的 alpha 还原成精修之前。"), false, this);
    m_resetButton = makeButton2(nullptr, tr("重置这帧"),
                                tr("恢复默认参数，删除这帧的精修结果。"), true, this);
    // B1：以前没有“应用到导出”——精修出的 alpha 只在 refined/ 里，
    // 导出页读的是抠像出的 alpha，精修白做还不提示。
    m_applyButton = makeButton2(nullptr, tr("应用到导出"),
                                tr("把已精修的帧合并进导出用的 alpha 序列：精修过的帧用精修版，没修过的仍用原版。"),
                                true, this);
    toolbar->addWidget(m_refineButton);
    toolbar->addWidget(m_undoButton);
    toolbar->addWidget(m_resetButton);
    toolbar->addWidget(m_applyButton);
    toolbar->addWidget(new MatteTaskBar(m_bridge, QStringLiteral("refine"),
                                        m_statusLabel, this));
    toolbar->addStretch();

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
    connect(m_applyButton, &ActionButton::clicked, this, &RefinePage::onApplyRefinedClicked);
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
    // 切页回来重建页面时，撤销按钮按共享 project 里的备份恢复：
    // 备份路径记在 project 里就是为了不断这个。
    m_undoButton->setEnabled(!m_project->undoAlphaPath.isEmpty() &&
                             QFile::exists(m_project->undoAlphaPath));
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
    sendWithRetry2(this, [this] {
        if (m_pendingRequest != -1 || !m_bridge->isRunning()) {
            return 0;  // 有别的请求在跑，或桥没起来：别发也别重试
        }
        m_pendingAction = QStringLiteral("loadModels");
        m_pendingRequest = m_bridge->sendRequest(QStringLiteral("getModelStatus"), {});
        return m_pendingRequest;
    });
}

void RefinePage::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    // R13-1：同粗选页——关键帧上限按当前工程刷新，截了范围时提示偏移。
    if (m_project->frames > 0) {
        m_frameSpin->setMaximum(m_project->frames - 1);
    }
    QString tip = tr("关键帧：第几帧有问题就修第几帧，不要全片跑。");
    if (m_project->startFrame > 0) {
        tip += tr("注意：这段是从原片第 %1 帧开始截的，帧号从 0 开始数——"
                  "第 0 帧就是原片第 %1 帧。")
                   .arg(m_project->startFrame);
    }
    m_frameSpin->setToolTip(tip);
}

void RefinePage::onRefineClicked() {
    if (m_pendingRequest != -1) {
        return;
    }
    if (m_project->frameDir.isEmpty() || m_project->maskPath.isEmpty()) {
        m_statusLabel->setText(tr("先跑完粗选跟踪，再来修有问题的帧"));
        MatteBoxErrorLog::record(QStringLiteral("refine"), tr("对这帧精修"),
                                 QStringLiteral("NO_MASK"),
                                 tr("先跑完粗选跟踪，再来修有问题的帧。"));
        return;
    }
    const int frame = m_frameSpin->value();
    if (frame < 0 || (m_project->frames > 0 && frame >= m_project->frames)) {
        m_statusLabel->setText(tr("关键帧号超出范围：这段片子共 %1 帧")
                                   .arg(m_project->frames));
        MatteBoxErrorLog::record(QStringLiteral("refine"), tr("对这帧精修"),
                                 QStringLiteral("FRAME_OUT_OF_RANGE"),
                                 tr("关键帧号 %1 超出范围：这段片子共 %2 帧。")
                                     .arg(frame).arg(m_project->frames));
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
        MatteBoxErrorLog::record(QStringLiteral("refine"), tr("对这帧精修"),
                                 QStringLiteral("NO_FRAME_IMAGE"),
                                 tr("找不到第 %1 帧的图片：%2").arg(frame).arg(image));
        return;
    }
    if (!QFile::exists(mask)) {
        m_statusLabel->setText(tr("找不到第 %1 帧的粗 mask：%2，先在粗选页跟踪")
                                   .arg(frame).arg(mask));
        MatteBoxErrorLog::record(QStringLiteral("refine"), tr("对这帧精修"),
                                 QStringLiteral("NO_MASK"),
                                 tr("找不到第 %1 帧的粗 mask：%2，先在粗选页跟踪。")
                                     .arg(frame).arg(mask));
        return;
    }
    const QString out = QDir(QDir(m_project->outDir).filePath(QStringLiteral("refined")))
                            .filePath(QStringLiteral("alpha_%04d.png").arg(frame));
    // 撤销备份必须在精修之前做：以前是精修完把新 alpha 拷成 .bak，
    // 撤销等于把新 alpha 拷回新 alpha，根本没撤销。
    // 备份路径记在共享的 project 里（不是页面成员）：切页会销毁页面，
    // 记成员里的话切页回来撤销按钮就没了，备份文件还在磁盘上。
    m_project->lastAlphaPath = out;
    m_project->undoAlphaPath.clear();
    if (QFile::exists(out)) {
        m_project->undoAlphaPath = out + QStringLiteral(".bak");
        QFile::remove(m_project->undoAlphaPath);  // copy 不覆盖已存在的文件，先删旧备份
        if (!QFile::copy(out, m_project->undoAlphaPath)) {
            m_project->undoAlphaPath.clear();
        }
    }
    QJsonObject params;
    params[QStringLiteral("window")] = QStringLiteral("精修");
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
    if (m_project->undoAlphaPath.isEmpty() || m_project->lastAlphaPath.isEmpty() ||
        !QFile::exists(m_project->undoAlphaPath)) {
        return;
    }
    // 先拷到临时文件、确认拷好了，再替换原文件：以前是删了原文件再拷，
    // 拷失败（比如磁盘满了）原文件就没了，找不回来。
    const QString tmp = m_project->lastAlphaPath + QStringLiteral(".undo_tmp");
    QFile::remove(tmp);  // 上次失败可能留了临时文件，copy 不覆盖，先清掉
    if (!QFile::copy(m_project->undoAlphaPath, tmp)) {
        m_statusLabel->setText(tr("撤销失败：备份文件拷不出来，可能是磁盘满了"));
        return;
    }
    if (QFile::exists(m_project->lastAlphaPath) && !QFile::remove(m_project->lastAlphaPath)) {
        QFile::remove(tmp);
        m_statusLabel->setText(tr("撤销失败：删不掉现在的 alpha 文件"));
        return;
    }
    if (!QFile::rename(tmp, m_project->lastAlphaPath)) {
        m_statusLabel->setText(tr("撤销失败：还原文件时出错"));
        return;
    }
    m_undoButton->setEnabled(false);
    m_statusLabel->setText(tr("已撤销这帧的精修"));
}

void RefinePage::onResetClicked() {
    // B18：以前只重置几个 spin 值，不删任何文件，文档却写“清空这帧
    // 的精修结果”——是假话。现在真删这帧的精修 alpha 和它的备份。
    const int frame = m_frameSpin->value();
    const QString out = QDir(QDir(m_project->outDir).filePath(QStringLiteral("refined")))
                            .filePath(QStringLiteral("alpha_%04d.png").arg(frame));
    bool deleted = false;
    if (QFile::exists(out)) {
        deleted = QFile::remove(out);
    }
    if (!m_project->undoAlphaPath.isEmpty() && QFile::exists(m_project->undoAlphaPath)) {
        QFile::remove(m_project->undoAlphaPath);
        m_project->undoAlphaPath.clear();
    }
    m_undoButton->setEnabled(false);
    m_threshold->setValue(0.5);
    m_coreErode->setValue(10);
    m_outerDilate->setValue(10);
    m_despill->setChecked(false);
    m_despillStrength->setValue(50);
    m_feather->setValue(0);
    m_blurRadius->setValue(0);
    m_shrinkExpand->setValue(0);
    saveParams();
    m_statusLabel->setText(deleted ? tr("已重置为默认值，并删除了第 %1 帧的精修结果").arg(frame)
                                   : tr("已重置为默认值（这帧本来就没精修过）"));
}

void RefinePage::onApplyRefinedClicked() {
    // B1：把 refined/ 里的精修 alpha 合并进导出序列。桥的 applyRefined
    // 方法：全拷抠像 alpha 一份，再按帧号用精修版覆盖，返回合并后的
    // pattern；导出页改用这个 pattern。
    if (m_pendingRequest != -1) {
        return;
    }
    if (m_project->alphaPattern.isEmpty()) {
        m_statusLabel->setText(tr("先跑完抠像，再应用精修结果"));
        MatteBoxErrorLog::record(QStringLiteral("refine"), tr("应用到导出"),
                                 QStringLiteral("NO_ALPHA"),
                                 tr("先跑完抠像，再应用精修结果。"));
        return;
    }
    QJsonObject params;
    params[QStringLiteral("window")] = QStringLiteral("精修");
    params[QStringLiteral("alpha_pattern")] = m_project->alphaPattern;
    params[QStringLiteral("refined_dir")] =
        QDir(m_project->outDir).filePath(QStringLiteral("refined"));
    params[QStringLiteral("out_dir")] = m_project->outDir;
    m_pendingAction = QStringLiteral("applyRefined");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("applyRefined"), params,
                                             600000);
    if (m_pendingRequest != -1) {
        setBusy(true);
    }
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
        if (!ok) {
            MatteBoxErrorLog::recordError(QStringLiteral("refine"),
                                         tr("读模型列表"), payload);
        }
        if (ok) {
            const QJsonArray models = payload.value(QStringLiteral("models")).toArray();
            const QString saved = settingsValue2("mattebox/refine/model",
                                                 "vitmatte_base").toString();
            for (const QJsonValue &v : models) {
                const QJsonObject m = v.toObject();
                if (m.value(QStringLiteral("module")).toString() != QStringLiteral("vitmatte")) {
                    continue;
                }
                // B19：MEMatte / BiRefNet 在 Phase 1 的 ViTMatte runner
                // 里跑不了，别放进下拉让用户下完 111MB 才报错。
                if (!m.value(QStringLiteral("supported")).toBool(true)) {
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
    if (m_pendingAction == QStringLiteral("applyRefined")) {
        if (!ok) {
            if (payload.value(QStringLiteral("code")).toString() ==
                QStringLiteral("TASK_STOPPED")) {
                m_statusLabel->setText(tr("已停止：应用精修没跑完"));
                return;
            }
            MatteBoxErrorLog::recordError(QStringLiteral("refine"),
                                         tr("应用到导出"), payload);
            m_statusLabel->setText(tr("应用精修失败：") + bridgeErrorText2(payload));
            return;
        }
        // B1：导出页从此用合并后的 alpha 序列（精修过的帧是精修版，
        // 没修过的仍是抠像原版），不是只改了 refined/ 里那几帧。
        m_project->alphaPattern = payload.value(QStringLiteral("alpha_pattern")).toString();
        m_statusLabel->setText(tr("已应用到导出：共 %1 帧，其中精修过 %2 帧，去导出页导出即可。")
                                   .arg(payload.value(QStringLiteral("frames")).toInt())
                                   .arg(payload.value(QStringLiteral("refined_frames")).toInt()));
        return;
    }
    if (!ok) {
        if (payload.value(QStringLiteral("code")).toString() ==
            QStringLiteral("TASK_STOPPED")) {
            m_statusLabel->setText(tr("已停止：精修没跑完，半成品不完整"));
            return;
        }
        MatteBoxErrorLog::recordError(QStringLiteral("refine"),
                                      tr("对这帧精修"), payload);
        m_statusLabel->setText(tr("精修失败：") + bridgeErrorText2(payload));
        return;
    }
    m_project->lastAlphaPath = payload.value(QStringLiteral("alpha")).toString();
    // 撤销只在精修前备过份时才可用：备份是 onRefineClicked 里拷的旧 alpha，
    // 这里不要再把新 alpha 拷成 .bak（以前就是这么干的，撤销等于没撤）。
    m_undoButton->setEnabled(!m_project->undoAlphaPath.isEmpty() &&
                             QFile::exists(m_project->undoAlphaPath));
    QString done = tr("精修完成：%1，未知带宽 %2px。\n修完点“应用到导出”，导出才会用精修版。")
                       .arg(m_project->lastAlphaPath)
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
    m_outDirEdit->setToolTip(tr("输出目录：不填就按镜头名自动建子文件夹（<输出目录>/<视频文件名>/）。"));
    m_prefixEdit = new QLineEdit(QStringLiteral("clip"), this);
    m_prefixEdit->setToolTip(tr("文件名前缀：如 clip_fg_0000.png。"));
    m_fpsSpin = new QSpinBox(this);
    m_fpsSpin->setRange(1, 120);
    m_fpsSpin->setValue(25);
    m_fpsSpin->setToolTip(tr("帧率：跟原片走；没读到原片帧率时默认 25。"));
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
    toolbar->addWidget(new MatteTaskBar(m_bridge, QStringLiteral("export"),
                                        m_statusLabel, this));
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
                                  tr("帧率：跟原片走；没读到原片帧率时默认 25。")));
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
    // B5：帧率跟原片走——以前写死默认 25，30/60fps 的片子导出会变慢速。
    // 用户自己改过就用改过的值；没改过就跟导入时读到的原片帧率。
    if (RuntimePaths::settings().contains(QStringLiteral("mattebox/export/fps"))) {
        m_fpsSpin->setValue(settingsValue2("mattebox/export/fps", 25).toInt());
    } else if (m_project->fps > 0) {
        m_fpsSpin->setValue(qBound(1, static_cast<int>(qRound(m_project->fps)), 120));
    } else {
        m_fpsSpin->setValue(25);
    }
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
    sendWithRetry2(this, [this] {
        if (m_pendingRequest != -1 || !m_bridge->isRunning()) {
            return 0;  // 有别的请求在跑，或桥没起来：别发也别重试
        }
        m_pendingAction = QStringLiteral("loadCompressions");
        m_pendingRequest = m_bridge->sendRequest(QStringLiteral("listExrCompressions"), {});
        return m_pendingRequest;
    });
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
    // 注意：只有这两种格式才强制勾上；PNG 序列可以单导一边，别动用户
    // 存好的勾选——以前这里不管什么格式都 setChecked(true)，每次打开
    // 导出页（构造函数里也会调一次）都把“只导前景”的设置盖掉了。
    const bool needsBoth = format != QStringLiteral("png_sequence");
    if (needsBoth) {
        m_fgCheck->setChecked(true);
        m_alphaCheck->setChecked(true);
    }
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
        MatteBoxErrorLog::record(QStringLiteral("export"), tr("开始导出"),
                                 QStringLiteral("NO_INPUT"),
                                 tr("先跑完抠像，再来导出。"));
        return;
    }
    saveParams();
    QJsonObject params;
    params[QStringLiteral("window")] = QStringLiteral("导出");
    params[QStringLiteral("format")] = m_formatCombo->currentData().toString();
    params[QStringLiteral("fg_pattern")] = m_project->fgPattern;
    params[QStringLiteral("alpha_pattern")] = m_project->alphaPattern;
    // B18：以前没选目录就直接写进 outDir，多个镜头会混在一起。
    // 现在默认按镜头名建子文件夹：<outDir>/<视频文件名>/。
    QString outDir = m_outDirEdit->text();
    if (outDir.isEmpty()) {
        outDir = QDir(m_project->outDir)
                     .filePath(QFileInfo(m_project->videoPath).baseName());
    }
    params[QStringLiteral("out_dir")] = outDir;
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
        if (!ok) {
            MatteBoxErrorLog::recordError(QStringLiteral("export"),
                                         tr("读 EXR 压缩列表"), payload);
        }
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
        if (payload.value(QStringLiteral("code")).toString() ==
            QStringLiteral("TASK_STOPPED")) {
            // 用户点的停止：不算失败。ProRes/MP4 的半截文件已删，
            // PNG/EXR 的半截序列留在输出目录，消息里写清了“不完整”。
            m_outputView->setMarkdownText(bridgeErrorText2(payload));
            m_statusLabel->setText(tr("已停止：导出没跑完，半成品不完整"));
            return;
        }
        MatteBoxErrorLog::recordError(QStringLiteral("export"),
                                      tr("开始导出"), payload);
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
