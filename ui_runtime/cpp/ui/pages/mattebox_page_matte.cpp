// 抠像页实现：MatAnyone2 时间抠像。

#include "mattebox_page_matte.h"
#include "mattebox_page_utils.h"
#include "mattebox_param_card.h"
#include "mattebox_model_select.h"
#include "mattebox_page_shell.h"
#include "mattebox_page_switch.h"
#include "../windows/mattebox_shortcuts.h"

#include "../controls/app_toast.h"

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../controls/action_button.h"
#include "../controls/markdown_view.h"
#include "../controls/segmented_control.h"
#include "../controls/number_input.h"
#include "../controls/option_select.h"
#include "../controls/scale_slider.h"
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include "../controls/task_progress.h"
#include <QKeySequence>
#include <QShortcut>
#include <QtMath>
#include <QVBoxLayout>

// ------------------------------------------------------------------ 抠像页
MattePage::MattePage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                     QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project),
      m_segmentBase(project ? project->startFrame : 0) {
    m_presetCombo = new OptionSelect(this);
    // “1080p 画质（默认推荐）”比框宽 5 像素，整行宽也放不下，改叫
    // “1080p 画质（默认）”，完整显示；全名放提示里。
    m_presetCombo->addItem(tr("1080p 画质（默认）"), QStringLiteral("1080p_quality"));
    m_presetCombo->addItem(tr("1080p 快速"), QStringLiteral("1080p_fast"));
    m_presetCombo->addItem(tr("4K 代理"), QStringLiteral("4k_proxy"));
    m_presetCombo->addItem(tr("存档"), QStringLiteral("archive"));
    m_presetCombo->setToolTip(tr("预设：一键套一组参数，套完还能再单项改。1080p 画质是默认推荐。"));
    // 第 3 轮：预设名别截断——以前“1080p 画质（默认…”只剩一半。
    // 下拉按内容定宽，卡片里也给它撑满。
    m_presetCombo->setSizeAdjustPolicy(QComboBox::AdjustToContentsOnFirstShow);
    m_presetCombo->setMinimumWidth(170);
    m_modelCombo = new OptionSelect(this);
    // B-L4：以前 tooltip 说“RVM 是商用安全备选”——RVM 是 Phase 2 未接通，
    // 本版只能用 MatAnyone / MatAnyone 2，别让用户以为 RVM 能当备选。
    m_modelCombo->setToolTip(tr("模型：本版只能用 MatAnyone / MatAnyone 2（RVM 是 Phase 2 未接通）。"));
    // 参数行全部走 PageShared 的公用滑条（makeSliderRow）：中文标签左、
    // 滑条中间、数值右对齐；页里不自己拼滑条。英文只放 tooltip 里。
    // 注意：这里只建滑条、记行布局，值由后面的 loadParams() 从配置里恢复。
    QLayout *warmupRow = PageShared::makeSliderRow(
        tr("预热帧数"), 0, 30, 1, 10, QString(),
        tr("预热帧数（warmup）：首帧重复跑的次数。默认 10；首帧不稳调大。范围 0-30。"),
        &m_warmup);
    QLayout *erodeRow = PageShared::makeSliderRow(
        tr("腐蚀"), 0, 30, 1, 10, QStringLiteral("px"),
        tr("腐蚀（erode）：把 mask 往里缩的像素数。默认 10；头发在 mask 里面就调大。范围 0-30。"),
        &m_erode);
    QLayout *dilateRow = PageShared::makeSliderRow(
        tr("膨胀"), 0, 30, 1, 10, QStringLiteral("px"),
        tr("膨胀（dilate）：把 mask 往外扩的像素数。默认 10；边缘丢了就调大。范围 0-30。"),
        &m_dilate);
    m_maxSizeCombo = new OptionSelect(this);
    m_maxSizeCombo->addItem(tr("1080（1080p 默认）"), 1080);
    m_maxSizeCombo->addItem(tr("720（快速）"), 720);
    m_maxSizeCombo->addItem(tr("1024"), 1024);
    m_maxSizeCombo->addItem(tr("1280（4K 代理）"), 1280);
    m_maxSizeCombo->addItem(tr("原片（不限）"), -1);
    m_maxSizeCombo->setToolTip(tr("处理尺寸（max-size）：短边超过这个值就降采样。1080p 默认 1080，4K 代理 1280；显存不够降到 720。"));
    m_maxSizeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContentsOnFirstShow);
    QLabel *memoryValue = nullptr;
    QLayout *memoryRow = PageShared::makeSliderRow(
        tr("短期记忆帧数"), 1, 32, 1, 8, tr("帧"),
        tr("短期记忆帧数（memory frames）：越多时间越稳、显存越大。默认 8。Phase 2 接入，本版先置灰。"),
        &m_memoryFrames, &memoryValue);
    m_memoryFrames->setEnabled(false);
    if (memoryValue) {
        memoryValue->setEnabled(false);
    }
    // 两个开关也是公用的 PageShared::Switch（44x24 药丸，开蓝关灰）。
    m_longTerm = new PageShared::Switch(this);
    m_longTerm->setToolTip(tr("长期记忆（long-term memory）：长镜头开，短镜头可关。默认开。Phase 2 接入，本版先置灰。"));
    m_longTerm->setEnabled(false);
    QLabel *anchorValue = nullptr;
    QLayout *anchorRow = PageShared::makeSliderRow(
        tr("锚点间隔"), 0, 240, 1, 48, tr("帧"),
        tr("锚点间隔（帧）：长镜头每 N 帧加一个锚点帧，前后双向传。默认 48；0 表示只用第 0 帧。Phase 2 接入，本版先置灰。"),
        &m_anchorEvery, &anchorValue);
    m_anchorEvery->setEnabled(false);
    if (anchorValue) {
        anchorValue->setEnabled(false);
    }
    m_temporalSmooth = new PageShared::Switch(this);
    m_temporalSmooth->setToolTip(tr("时间平滑（temporal smooth）：平掉逐帧闪烁。默认开。"));
    QLayout *smoothRow = PageShared::makeSliderRow(
        tr("平滑强度"), 0, 100, 1, 55, QString(),
        tr("平滑强度：0-1，默认 0.55；越大画面越稳，但边缘越容易糊；调小更锐利，但闪烁会回来。"),
        &m_smoothStrength, nullptr,
        [](int v) { return QString::number(v / 100.0, 'f', 2); });
    QLabel *deflickerValue = nullptr;
    QLayout *deflickerRow = PageShared::makeSliderRow(
        tr("去闪烁半径"), 0, 2, 1, 1, QString(),
        tr("去闪烁半径：0 关，1 是 3 帧中值，2 是 5 帧。默认 1。Phase 2 接入，本版先置灰（时间平滑已接通，见下面）。"),
        &m_deflicker, &deflickerValue);
    m_deflicker->setEnabled(false);
    if (deflickerValue) {
        deflickerValue->setEnabled(false);
    }
    // 开关行是公用的 switchRow（中文标签左、开关右对齐），别各写一份。
    QHBoxLayout *longTermRow = PageShared::switchRow(
        tr("长期记忆"), m_longTerm,
        tr("长期记忆（long-term memory）：长镜头开，短镜头可关。默认开。Phase 2 接入，本版先置灰。"));
    QHBoxLayout *temporalRow = PageShared::switchRow(
        tr("时间平滑"), m_temporalSmooth,
        tr("时间平滑（temporal smooth）：平掉逐帧闪烁。默认开。"));
    // 控制门禁：进度条归 TaskProgress 管，页面不准自己建原生进度条。
    m_progress = new TaskProgress(this);
    m_progress->setProgress(0, 100);
    // 输出区还留着成员（跑完/失败往里写字），但不再占布局：
    // 以前的大灰框占了半屏，画面被压小；状态只走下面的一行状态栏。
    m_outputView = new MarkdownView(this);
    m_outputView->setMarkdownText(tr("还没跑抠像。先在粗选页跟踪出第一帧 mask，再点“开始抠像”。"));
    m_outputView->setVisible(false);
    m_statusLabel = new QLabel(tr("就绪"), this);

    // 骨架是公用的 makePageShell（中间 + 右边 280px 参数区），别各写一份。
    // centre 是骨架中间区域 widget 上的布局（查看器 + 时间轴放这里）。
    PageShared::PageShell shell = PageShared::makePageShell(this);
    auto *centre = new QVBoxLayout(shell.centre);
    centre->setSpacing(8);
    auto *right = shell.rightContent;

    // 第 3 轮：左上那行工具栏（开始抠像 / 停止 / 导出日志）整个拿掉。
    // 开始按钮在时间轴行最右（绿色大按钮），停止是它旁边的“取消”，
    // 导出日志在查看器顶栏最右。MatteTaskBar 只留逻辑（不占布局、
    // 不显示），“取消”按钮调它的 requestStop() 走同一条停止协议。
    m_taskBar = new MatteTaskBar(m_bridge, QStringLiteral("matte"),
                                 m_statusLabel, this);
    m_taskBar->setVisible(false);

    // 中间大画面：默认 A/B 擦除（左边 A 原片、右边 B 结果，拖竖线对比）。
    m_viewer = new PageShared::CompareViewer(this);
    m_viewer->setToolTip(tr("大画面：左边 A 原片，右边 B 结果。上面切单窗口 / 双窗口 / A/B对比 / 擦除；"
                            "B 显示什么在顶栏的预览切换里切（原片/前景/Alpha/合成）。"));
    m_viewer->setPreviewSwitchVisible(true);  // 预览切换只在抠像页显示
    m_viewer->setExportLogVisible(true);      // 导出日志在顶栏最右
    // 第 4 轮：B 默认看 Alpha（参考图 B：Alpha 蒙版）。以前默认是原片，
    // B 和 A 显示同一张图，擦除线毫无意义，v3 截图里 B 角标“原片”就是这么来的。
    m_viewer->setViewMode(2);
    // 竖工具栏（悬浮在查看器画面右侧，从上到下画笔 / trimap 网格 /
    // 橡皮 / 套索 / 框选 / 取色笔 / 手形 / 放大镜，画笔默认选中蓝高亮）。
    // 画笔 / trimap / 橡皮画进遮罩（和精修页同一个 trimap_overlay_%04d.png，
    // 切到精修页时读回来），手形 / 放大镜是查看工具；套索 / 框选 /
    // 取色笔在抠像页没有对应的桥参数（抠像跑整段，不接选区；去溢色
    // 取色在精修页），按“没接通的按钮置灰 + tooltip 写明原因”的规矩
    // 置灰，不做点了没反应的假按钮。
    m_viewer->setTools({
        {QStringLiteral("brush"), QStringLiteral("brush"),
         tr("画笔"), tr("在边缘上画确定前景（白）：只让 ViTMatte 重算画过的地方。"),
         QString(), true, true},
        {QStringLiteral("trimap"), QStringLiteral("trimap"),
         tr("trimap"), tr("在边缘上画未知带（灰）：只让 ViTMatte 重算画过的那条带。"),
         QString(), true, true},
        {QStringLiteral("eraser"), QStringLiteral("eraser"),
         tr("橡皮"), tr("擦掉画过的笔迹（恢复成未画过）。"),
         QString(), true, true},
        {QStringLiteral("lasso"), QStringLiteral("lasso"),
         tr("套索"), tr("套索选区是 Phase 2，本版抠像页未接通（抠像跑整段，不接选区）。"),
         QString(), false, true},
        {QStringLiteral("marquee"), QStringLiteral("marquee"),
         tr("框选"), tr("框选是 Phase 2，本版抠像页未接通（抠像跑整段，不接选区；框选在粗选页）。"),
         QString(), false, true},
        {QStringLiteral("eyedropper"), QStringLiteral("eyedropper"),
         tr("取色笔"), tr("去溢色取色是 Phase 2，本版未接通（取色在精修页）。"),
         QString(), false, true},
        {QStringLiteral("hand"), QStringLiteral("hand"),
         tr("手形"), tr("拖动平移画面（只在固定缩放时有效）。"),
         QString(), true, true},
        {QStringLiteral("zoom"), QStringLiteral("zoom"),
         tr("放大镜"), tr("左键放大一档，右键缩小一档。"),
         QString(), true, true},
    });
    connect(m_viewer, &PageShared::CompareViewer::currentToolChanged, this,
            &MattePage::onToolChanged);
    // setTools 末尾默认选中第一项时发的 currentToolChanged 在上面
    // connect 之前就丢了（画布还留在默认 ToolSelect，画笔点下去没反应）：
    // 这里手动补一次初始工具，画布才真正是画笔。
    onToolChanged(m_viewer->currentTool());
    connect(m_viewer, &PageShared::CompareViewer::trimapChanged, this,
            &MattePage::onTrimapChanged);
    connect(m_viewer, &PageShared::CompareViewer::exportLogClicked, this,
            &MattePage::onExportLogClicked);
    connect(m_viewer, &PageShared::CompareViewer::fileDropped, this,
            [this](const QStringList &paths) { emit importFileRequested(paths); });
    centre->addWidget(m_viewer, 1);
    m_timeline = new PageShared::TimelineBar(this);
    m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryIdle);
    connect(m_timeline, &PageShared::TimelineBar::primaryStartClicked, this,
            &MattePage::onMatteClicked);
    connect(m_timeline, &PageShared::TimelineBar::primaryPauseClicked, this,
            &MattePage::onPauseClicked);
    connect(m_timeline, &PageShared::TimelineBar::primaryResumeClicked, this,
            &MattePage::onResumeClicked);
    connect(m_timeline, &PageShared::TimelineBar::primaryCancelClicked, this,
            [this] { if (m_taskBar) { m_taskBar->requestStop(); } });
    connect(m_timeline, &PageShared::TimelineBar::rangeChanged, this,
            &MattePage::onTimelineRangeChanged);
    centre->addWidget(m_timeline);
    centre->addWidget(m_progress);
    centre->addWidget(m_statusLabel);

    // 右边参数面板（约 280 像素）：按功能分卡片，一张卡一件事。
    // 第 3 轮：下拉框占整行宽（标签在上面、框在下面），别和标签挤一行——
    // 以前“预设”那行框只有 150 像素，“1080p 画质（默认推荐）”被截成
    // “1080p 画质（默…”，处理尺寸也一样。整行宽 240 像素，全名放得下。
    // 下拉行是公用的 makeFullWidthRow，别各写一份。
    QVBoxLayout *modelCard = nullptr;
    auto *modelCardBox = PageShared::makeParamCard(tr("模型"), this, &modelCard);
    PageShared::makeFullWidthRow(modelCard, tr("预设"), m_presetCombo,
                 tr("预设：一键套一组参数，套完还能再单项改。1080p 画质是默认推荐。"));
    PageShared::makeFullWidthRow(modelCard, tr("模型"), m_modelCombo,
                 tr("模型：本版只能用 MatAnyone / MatAnyone 2（RVM 是 Phase 2 未接通）。"));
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
    processCard->addLayout(warmupRow);
    processCard->addLayout(erodeRow);
    processCard->addLayout(dilateRow);
    PageShared::makeFullWidthRow(processCard, tr("处理尺寸"), m_maxSizeCombo,
                 tr("处理尺寸（max-size）：短边超过这个值就降采样。1080p 默认 1080，4K 代理 1280；显存不够降到 720。"));
    right->addWidget(processCardBox);

    QVBoxLayout *timeCard = nullptr;
    auto *timeCardBox = PageShared::makeParamCard(tr("时间记忆"), this, &timeCard);
    timeCard->addLayout(memoryRow);
    // 两个开关各占一行，开关右对齐。
    timeCard->addLayout(longTermRow);
    timeCard->addLayout(temporalRow);
    timeCard->addLayout(anchorRow);
    timeCard->addLayout(smoothRow);
    timeCard->addLayout(deflickerRow);
    right->addWidget(timeCardBox);

    // 第 3 轮：右边的“预览”卡拿掉了——预览切换搬到查看器顶栏中间，
    // 只留一处，不留两处。
    right->addStretch();

    connect(m_presetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MattePage::onPresetChanged);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &MattePage::onBridgeRequestFinished);
    connect(m_bridge, &MatteboxBridgeClient::bridgeEvent, this,
            &MattePage::onBridgeEvent);
    connect(m_bridge, &MatteboxBridgeClient::pauseFinished, this,
            &MattePage::onPauseFinished);
    connect(m_viewer, &PageShared::CompareViewer::viewChanged, this,
            &MattePage::onViewChanged);
    connect(m_timeline, &PageShared::TimelineBar::frameChanged, this,
            &MattePage::onTimelineFrameChanged);
    // 快捷键（Fusion 9.0.2，见 mattebox_shortcuts.h）：键位存在设置里，
    // 用户在“编辑 → 快捷键设置”里改过就按改过的来，没改过按 Fusion 默认。
    // 主键 + 备用键都接（[ 和 ← 都是上一帧）。
    auto addShortcut = [this](const QString &id, bool alt, auto slot) {
        const QKeySequence seq = MatteboxShortcuts::sequence(id, alt);
        if (seq.isEmpty()) {
            return;
        }
        auto *sc = new QShortcut(seq, this);
        connect(sc, &QShortcut::activated, this, slot);
    };
    addShortcut(QStringLiteral("play_pause"), false, [this] { m_timeline->playPause(); });
    addShortcut(QStringLiteral("reverse"), false, [this] { m_timeline->playReverse(); });
    addShortcut(QStringLiteral("stop_play"), false, [this] { m_timeline->stopPlayback(); });
    addShortcut(QStringLiteral("forward"), false, [this] { m_timeline->playForward(); });
    addShortcut(QStringLiteral("prev_frame"), false, [this] { m_timeline->stepFrame(-1); });
    addShortcut(QStringLiteral("prev_frame"), true, [this] { m_timeline->stepFrame(-1); });
    addShortcut(QStringLiteral("next_frame"), false, [this] { m_timeline->stepFrame(1); });
    addShortcut(QStringLiteral("next_frame"), true, [this] { m_timeline->stepFrame(1); });
    addShortcut(QStringLiteral("jump10_back"), false, [this] { m_timeline->jumpFrames(-10); });
    addShortcut(QStringLiteral("jump10_fwd"), false, [this] { m_timeline->jumpFrames(10); });
    addShortcut(QStringLiteral("range_start"), false, [this] { m_timeline->jumpToRangeStart(); });
    addShortcut(QStringLiteral("range_end"), false, [this] { m_timeline->jumpToRangeEnd(); });
    addShortcut(QStringLiteral("viewer_left"), false, [this] { setView(0); });
    addShortcut(QStringLiteral("viewer_right"), false, [this] { setView(3); });
    addShortcut(QStringLiteral("buffer_a"), false, [this] { setView(0); });
    addShortcut(QStringLiteral("buffer_b"), false, [this] { setView(3); });
    addShortcut(QStringLiteral("toggle_wipe"), false, [this] {
        m_viewer->setMode(m_viewer->mode() == PageShared::CompareViewer::WipeCompare
                              ? PageShared::CompareViewer::Single
                              : PageShared::CompareViewer::WipeCompare);
    });
    addShortcut(QStringLiteral("channel_r"), false, [this] { setChannel(1); });
    addShortcut(QStringLiteral("channel_g"), false, [this] { setChannel(2); });
    addShortcut(QStringLiteral("channel_b"), false, [this] { setChannel(3); });
    addShortcut(QStringLiteral("channel_a"), false, [this] { setChannel(4); });
    addShortcut(QStringLiteral("channel_c"), false, [this] { setChannel(0); });
    addShortcut(QStringLiteral("channel_m"), false, [this] { setChannel(4); });
    // 小键盘 +/- 也能缩放（Fusion 9 核实：=/- 和小键盘 +/- 都行）。
    addShortcut(QStringLiteral("zoom_in"), true, [this] {
        const int cur = m_viewer->zoomPercent();
        for (const int level : {25, 50, 100, 200}) {
            if (level > cur) { m_viewer->setZoomPercent(level); return; }
        }
    });
    addShortcut(QStringLiteral("zoom_out"), true, [this] {
        const int cur = m_viewer->zoomPercent();
        int target = 0;
        for (const int level : {25, 50, 100, 200}) {
            if (level < cur) { target = level; }
        }
        m_viewer->setZoomPercent(target);
    });
    addShortcut(QStringLiteral("fit_viewer"), false, [this] { m_viewer->setZoomPercent(0); });
    addShortcut(QStringLiteral("zoom_100"), false, [this] { m_viewer->setZoomPercent(100); });
    addShortcut(QStringLiteral("zoom_in"), false, [this] {
        const int cur = m_viewer->zoomPercent();
        for (const int level : {25, 50, 100, 200}) {
            if (level > cur) { m_viewer->setZoomPercent(level); return; }
        }
    });
    addShortcut(QStringLiteral("zoom_out"), false, [this] {
        const int cur = m_viewer->zoomPercent();
        int target = 0;
        for (const int level : {25, 50, 100, 200}) {
            if (level < cur) { target = level; }
        }
        m_viewer->setZoomPercent(target);
    });
    addShortcut(QStringLiteral("save"), false, [this] {
        saveParams();
        m_statusLabel->setText(tr("已保存"));
    });
    auto *startShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+R")), this);
    connect(startShortcut, &QShortcut::activated, this, &MattePage::onMatteClicked);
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
    for (ScaleSlider *slider : {m_warmup, m_erode, m_dilate, m_memoryFrames,
                            m_anchorEvery, m_deflicker, m_smoothStrength}) {
        connect(slider, &QSlider::valueChanged,
                this, &MattePage::saveParams);
    }
    connect(m_longTerm, &PageShared::Switch::toggled, this, &MattePage::saveParams);
    connect(m_temporalSmooth, &PageShared::Switch::toggled, this, &MattePage::saveParams);
    connect(m_maxSizeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MattePage::saveParams);
    connect(m_modelCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MattePage::saveParams);
    // 时间轴按工程里的帧数/帧文件夹建；切页回来页面重建，这里重建一次。
    m_timeline->setFrames(m_project->frames, m_project->frameDir, m_project->fps);
    updateResultPreview();
    // 第 4 轮截图 / 演示专用（默认关闭）：环境变量 MATTEBOX_DEMO_ALPHA_PATTERN /
    // MATTEBOX_DEMO_FG_PATTERN 指向预先算好的 alpha / 前景序列
    // （如 /tmp/xxx/alpha_%04d.png），只用来在截图里让 B 显示该图的
    // Alpha，不跑模型、不伪造成功状态、不改任何产品逻辑；变量没设时
    // 这段什么都不做。B 的 alpha 是截图前在截图机上用 GrabCut 对同一张
    // 实拍照片算的演示蒙版（不是 MatAnyone 2 的结果），正式发布前可删掉这段。
    if (const QString demoAlpha = qEnvironmentVariable("MATTEBOX_DEMO_ALPHA_PATTERN");
        !demoAlpha.isEmpty()) {
        m_project->alphaPattern = demoAlpha;
        m_project->fgPattern =
            qEnvironmentVariable("MATTEBOX_DEMO_FG_PATTERN");
        m_viewer->setViewMode(2);  // B 看 Alpha
        updateResultPreview();
    }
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
    // 画过的遮罩（trimap_overlay_%04d.png）：切到这帧时读回来显示，
    // 画笔接着画；没画过就是空图，不显示。
    if (!m_project->outDir.isEmpty()) {
        const QString overlayPath = PageShared::trimapOverlayPath(
            m_project->outDir, frame);
        const QImage overlay = PageShared::loadTrimapOverlay(overlayPath);
        m_viewer->setTrimapOverlay(overlay);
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
    // 平滑强度存的是 0.00-1.00 的小数，滑条是 0-100 的整数，换算一下。
    m_smoothStrength->setValue(qRound(
        PageShared::settingsValue("mattebox/matte/smooth_strength", 0.55).toDouble() * 100));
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
    PageShared::setSettingsValue("mattebox/matte/smooth_strength", m_smoothStrength->value() / 100.0);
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
    // 第 3 轮：底下那行“已套用预设：1080p 画质（默认推荐：…)”拿掉了，
    // 参考图里没有这行；套完参数本身已经变了，状态栏回“就绪”就行。
    m_statusLabel->setText(tr("就绪"));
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
    // 暂停中点“开始抠像”没用：要按“继续”，不是重跑一遍。
    if (m_timeline &&
        m_timeline->primaryState() == PageShared::TimelineBar::PrimaryPaused) {
        m_statusLabel->setText(tr("任务暂停中：点“继续”接着跑，不用重按开始。"));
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
    params[QStringLiteral("temporal_smooth_strength")] = m_smoothStrength->value() / 100.0;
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
    if (m_timeline) {
        m_timeline->setPrimaryState(
            busy ? PageShared::TimelineBar::PrimaryRunning
                 : PageShared::TimelineBar::PrimaryIdle);
    }
    m_statusLabel->setText(busy ? tr("正在抠像…（时间比较长，别关窗口）") : tr("就绪"));
}

void MattePage::onPauseClicked() {
    if (!m_bridge->pauseCurrentTask()) {
        m_statusLabel->setText(tr("没有正在跑的任务，不用暂停。"));
    }
}

void MattePage::onResumeClicked() {
    if (!m_bridge->resumeCurrentTask()) {
        m_statusLabel->setText(tr("没有暂停的任务，不用继续。"));
    }
}

void MattePage::onPauseFinished(bool ok, const QJsonObject &payload) {
    const QString state = payload.value(QStringLiteral("state")).toString();
    const QString message = payload.value(QStringLiteral("message")).toString();
    if (!ok) {
        // 15 秒没回 / 桥退了：按钮状态不动，用户再点一次。
        m_statusLabel->setText(message.isEmpty() ? tr("暂停/继续没确认，再点一次试试。")
                                                 : message);
        return;
    }
    if (state == QStringLiteral("paused")) {
        if (m_timeline) {
            m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryPaused);
        }
    } else if (state == QStringLiteral("running")) {
        if (m_timeline) {
            m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryRunning);
        }
    }
    // unsupported（Windows 没 SIGSTOP）等状态：只提示，不改按钮。
    if (!message.isEmpty()) {
        m_statusLabel->setText(message);
    }
}

void MattePage::onTimelineRangeChanged(int inFrame, int outFrame) {
    // 时间轴的入/出点是段内帧号，抠像发给桥的是原片绝对帧号。
    if (m_project) {
        m_project->startFrame = m_segmentBase + inFrame;
        m_project->endFrame = m_segmentBase + outFrame;
    }
    m_statusLabel->setText(tr("渲染范围：第 %1 – %2 帧").arg(inFrame).arg(outFrame));
}

void MattePage::onToolChanged(const QString &id) {
    // 竖工具栏切模式：画笔 / trimap / 橡皮画进遮罩，手形 / 放大镜
    // 是查看工具。套索 / 框选 / 取色笔在抠像页未接通，工具栏里是
    // 置灰的，点不到这里；万一点到了也只提示，不装样子。
    if (id == QStringLiteral("brush")) {
        m_viewer->setToolMode(PageShared::CompareViewer::ToolBrush);
    } else if (id == QStringLiteral("trimap")) {
        m_viewer->setToolMode(PageShared::CompareViewer::ToolTrimap);
    } else if (id == QStringLiteral("eraser")) {
        m_viewer->setToolMode(PageShared::CompareViewer::ToolEraser);
    } else if (id == QStringLiteral("hand")) {
        m_viewer->setToolMode(PageShared::CompareViewer::ToolHand);
    } else if (id == QStringLiteral("zoom")) {
        m_viewer->setToolMode(PageShared::CompareViewer::ToolZoom);
    } else {
        m_statusLabel->setText(tr("这个工具是 Phase 2，本版抠像页还没接通。"));
    }
}

void MattePage::onTrimapChanged() {
    // 画笔一笔松开：把遮罩存盘（trimap_overlay_%04d.png），精修时
    // runner 叠到 trimap 上；切到这帧时 updateResultPreview 会读回来。
    if (m_project->outDir.isEmpty()) {
        return;
    }
    const int frame = m_timeline ? m_timeline->frame() : 0;
    const QString path = PageShared::trimapOverlayPath(m_project->outDir, frame);
    if (!PageShared::saveTrimapOverlay(m_viewer->trimapOverlay(), path)) {
        m_statusLabel->setText(tr("遮罩存不下来：%1").arg(path));
    }
}

void MattePage::onExportLogClicked() {
    PageShared::exportLogFor(QStringLiteral("matte"), this, m_statusLabel);
}

void MattePage::setView(int index) {
    m_viewer->setViewMode(index);
    onViewChanged(index);
}

void MattePage::setChannel(int channel) {
    m_viewer->setChannel(channel);
    m_statusLabel->setText(channel == 0   ? tr("全彩")
                             : channel == 1 ? tr("红色通道")
                             : channel == 2 ? tr("绿色通道")
                             : channel == 3 ? tr("蓝色通道")
                                            : tr("Alpha 通道"));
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
            // CC 2026-12-10 确认：下拉只列已下载的模型。applyInstalledModels
            // 一次做完填下拉 + 提示行显隐（一个都没装时显示提示行，
            // 而不是把“（未下载）”的条目列出来当可选）。
            const int installedCount = PageShared::applyInstalledModels(
                m_modelCombo, models, QStringLiteral("matanyone2"),
                PageShared::settingsValue("mattebox/matte/model",
                                          "matanyone2").toString(),
                m_modelHint);
            m_timeline->setPrimaryEnabled(installedCount > 0);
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

