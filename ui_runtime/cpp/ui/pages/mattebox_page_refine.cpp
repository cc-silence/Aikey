// 精修页实现：ViTMatte 修 alpha。

#include "mattebox_page_refine.h"
#include "../windows/mattebox_shortcuts.h"
#include "mattebox_page_utils.h"
#include "mattebox_param_card.h"
#include "mattebox_model_select.h"
#include "mattebox_page_shell.h"
#include "mattebox_task_bar.h"
#include "mattebox_tool_bar.h"

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../controls/action_button.h"
#include <QShortcut>
#include "../controls/check_box.h"
#include "../controls/task_progress.h"
#include "../controls/number_input.h"
#include "../controls/option_select.h"
#include "../controls/scale_slider.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QPainter>
#include <QShowEvent>
#include <QtMath>
#include <QVBoxLayout>

// ------------------------------------------------------------------ 精修页
RefinePage::RefinePage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project) {
    // 控件先建好，布局在文件后面（makePageShell 那块）再排。
    m_frameSpin = new NumberInput(this);
    m_frameSpin->setRange(0, 1000000);
    m_frameSpin->setToolTip(tr("关键帧：第几帧有问题就修第几帧，不要全片跑。"));
    m_modelCombo = new OptionSelect(this);
    m_modelCombo->setToolTip(tr("模型：默认 ViTMatte 大版，头发丝更细。"));
    // 连续值全部用公用滑条行（makeSliderRow），在下面各卡里建：
    // 阈值（0-100，显示 v/100.0）、核心腐蚀/外扩（0-64px）、
    // 去溢色强度（0-100）、羽化/模糊（0-5px）、收缩/扩张（-5 到 +5px）。
    // 不再用 NumberInput 各写一行（阈值 ×100 那套换算两页各写一份是重复代码）。
    m_despill = new CheckBox(tr("去溢色"), this);  // 第 4 轮：同上，英文名 despill 放悬浮提示里，行才塞得下。
    m_despill->setToolTip(tr("去溢色（despill）：绿边/蓝边明显才开。默认关。"));

    // 状态 label 要先建：任务栏（停止 + 导出日志）要往它上面写字。
    m_statusLabel = new QLabel(tr("就绪：只修有问题的关键帧"), this);
    // 第 3 轮：左上那行横向工具栏（对这帧精修 / 撤销 / 重置 / 应用到导出 /
    // 停止 / 导出日志）整个拿掉，抠像页 v5 也是这么做的。开始按钮在
    // 时间轴行最右（绿色“▶ 对这帧精修”），停止是它旁边的“取消”，
    // 导出日志在查看器顶栏最右；MatteTaskBar 只留逻辑（不占布局、
    // 不显示），“取消”调它的 requestStop() 走同一条停止协议。
    // 撤销 / 重置 / 应用到导出在竖工具栏里。
    m_taskBar = new MatteTaskBar(m_bridge, QStringLiteral("refine"),
                                 m_statusLabel, this);
    m_taskBar->setVisible(false);

    // B-L3：精修进度条。ViTMatte runner 只发开始/结束两个进度点
    // （0% 和 100%），中间是不定进度，别干等。
    m_progress = new TaskProgress(this);
    m_progress->setProgress(0, 100);

    // 界面重设计：中间大画面（默认 A/B 擦除，A 原片、B alpha）+ 底部时间轴，右边卡片。
    // 骨架是公用的 makePageShell（中间 + 右边 280px 参数区），别各写一份。
    PageShared::PageShell shell = PageShared::makePageShell(this);
    auto *centre = new QVBoxLayout();
    centre->setSpacing(8);
    m_viewer = new PageShared::CompareViewer(this);
    m_viewer->setToolTip(tr("大画面：左边 A 原片，右边 B 结果。上面切单窗口 / 双窗口 / A/B对比 / 擦除；"
                            "B 显示什么在顶栏的预览切换里切（原片/前景/Alpha/合成）。"));
    // 竖工具栏（悬浮在查看器画面右侧）：边缘画笔 / trimap / 橡皮
    // 画进遮罩（精修时叠到 trimap 上），手形 / 放大镜是查看工具；
    // 取色笔 / 细节修复本版未接通，置灰 + 写清原因，不做假按钮。
    // 对这帧精修 / 撤销 / 重置这帧 / 应用到导出是一次性动作。
    m_viewer->setTools({
        {QStringLiteral("brush"), QStringLiteral("brush"),
         tr("边缘画笔"), tr("在边缘上画：画过的地方算一定前景，精修时优先按画的算。"),
         QStringLiteral("B"), true, true},
        {QStringLiteral("trimap"), QStringLiteral("trimap"),
         tr("trimap"), tr("在边缘上画未知带（灰）：只让 ViTMatte 重算画过的那条带。"),
         QString(), true, true},
        {QStringLiteral("eraser"), QStringLiteral("eraser"),
         tr("橡皮"), tr("擦掉画过的笔画，恢复成没画过。"),
         QStringLiteral("E"), true, true},
        {QStringLiteral("eyedropper"), QStringLiteral("eyedropper"),
         tr("取色笔"), tr("取色后自动定去溢色颜色是 Phase 2，本版未接通。"),
         QStringLiteral("I"), false, true},
        {QStringLiteral("hand"), QStringLiteral("hand"),
         tr("手形"), tr("拖动平移画面（只在固定缩放时有效）。"),
         QString(), true, true},
        {QStringLiteral("zoom"), QStringLiteral("zoom"),
         tr("放大镜"), tr("左键放大一档，右键缩小一档。"),
         QString(), true, true},
        {QStringLiteral("heal"), QStringLiteral("heal"),
         tr("细节修复"), tr("细节修复（破洞/缺块补画）是 Phase 2，本版未接通。"),
         QStringLiteral("J"), false, true},
        {QStringLiteral("refine"), QStringLiteral("play"),
         tr("对这帧精修"), tr("用 ViTMatte 精修选中的关键帧。"),
         QString(), true, false},
        {QStringLiteral("undo"), QStringLiteral("undo-2"),
         tr("撤销"), tr("把这帧的 alpha 还原成精修之前。"),
         QStringLiteral("Ctrl+Z"), true, false},
        {QStringLiteral("reset"), QStringLiteral("rotate-ccw"),
         tr("重置这帧"), tr("恢复默认参数，删除这帧的精修结果。"),
         QString(), true, false},
        {QStringLiteral("apply"), QStringLiteral("upload"),
         tr("应用到导出"), tr("把已精修的帧合并进导出用的 alpha 序列：精修过的帧用精修版，没修过的仍用原版。"),
         QString(), true, false},
    });
    connect(m_viewer, &PageShared::CompareViewer::toolActivated, this,
            [this](const QString &id) {
                if (id == QStringLiteral("refine")) {
                    onRefineClicked();
                } else if (id == QStringLiteral("undo")) {
                    onUndoClicked();
                } else if (id == QStringLiteral("reset")) {
                    onResetClicked();
                } else if (id == QStringLiteral("apply")) {
                    onApplyRefinedClicked();
                }
            });
    connect(m_viewer, &PageShared::CompareViewer::currentToolChanged, this,
            &RefinePage::onToolChanged);
    // setTools 末尾默认选中第一项时发的 currentToolChanged 在上面
    // connect 之前就丢了（画布还留在默认 ToolSelect，画笔点下去没反应）：
    // 这里手动补一次初始工具，画布才真正是画笔。
    onToolChanged(m_viewer->currentTool());
    // 工具快捷键真接上（以前 tooltip 写 B/E/Ctrl+Z 但没注册，按了没反应；
    // I/J 的工具本版置灰，不给快捷键）。
    {
        // 键位走登记表（MatteboxShortcuts），快捷键设置里改了这里跟着变；
        // 以前硬编码 B/E/Ctrl+Z，表里还没这三行，对不上。
        auto addToolShortcut = [this](const QString &actionId, const QString &id) {
            const QKeySequence seq = MatteboxShortcuts::sequence(actionId);
            if (seq.isEmpty()) {
                return;
            }
            auto *sc = new QShortcut(seq, this);
            connect(sc, &QShortcut::activated, this,
                    [this, id] { m_viewer->setCurrentTool(id); });
        };
        addToolShortcut(QStringLiteral("brush"), QStringLiteral("brush"));
        addToolShortcut(QStringLiteral("eraser"), QStringLiteral("eraser"));
        const QKeySequence undoSeq =
            MatteboxShortcuts::sequence(QStringLiteral("undo"));
        if (!undoSeq.isEmpty()) {
            auto *undo = new QShortcut(undoSeq, this);
            connect(undo, &QShortcut::activated, this, &RefinePage::onUndoClicked);
        }
    }
    connect(m_viewer, &PageShared::CompareViewer::trimapChanged, this,
            &RefinePage::onTrimapChanged);
    connect(m_viewer, &PageShared::CompareViewer::eyedropperPicked, this,
            &RefinePage::onEyedropperPicked);
    m_viewer->setPreviewSwitchVisible(true);  // 预览切换：原片 / 前景 / Alpha / 合成
    m_viewer->setExportLogVisible(true);      // 导出日志在顶栏最右
    connect(m_viewer, &PageShared::CompareViewer::exportLogClicked, this,
            &RefinePage::onExportLogClicked);
    connect(m_viewer, &PageShared::CompareViewer::fileDropped, this,
            [this](const QStringList &paths) { emit importFileRequested(paths); });
    centre->addWidget(m_viewer, 1);
    m_timeline = new PageShared::TimelineBar(this);
    m_timeline->setPrimaryLabels(tr("▶ 对这帧精修"),
        tr("用 ViTMatte 精修选中的关键帧。"),
        tr("❚❚ 暂停"), tr("暂停精修：runner 先停住不动，点“继续”接着跑，不用重头来。"),
        tr("▶ 继续"), tr("继续精修：从暂停的地方接着跑。"),
        tr("✕ 取消"), tr("取消精修：停掉当前任务，导航解开，能切页。"));
    m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryIdle);
    connect(m_timeline, &PageShared::TimelineBar::primaryStartClicked, this,
            &RefinePage::onRefineClicked);
    // 暂停/继续真接桥（以前只设了标签没 connect，点了没反应）。
    connect(m_timeline, &PageShared::TimelineBar::primaryPauseClicked, this,
            [this] {
                if (!m_bridge->pauseCurrentTask()) {
                    m_statusLabel->setText(tr("没有正在跑的任务，不用暂停。"));
                }
            });
    connect(m_timeline, &PageShared::TimelineBar::primaryResumeClicked, this,
            [this] {
                if (!m_bridge->resumeCurrentTask()) {
                    m_statusLabel->setText(tr("没有暂停的任务，不用继续。"));
                }
            });
    connect(m_bridge, &MatteboxBridgeClient::pauseFinished, this,
            [this](bool ok, const QJsonObject &payload) {
                const QString state = payload.value(QStringLiteral("state")).toString();
                const QString message = PageShared::displayText(
                    payload.value(QStringLiteral("message")).toString());
                if (ok && state == QStringLiteral("paused")) {
                    m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryPaused);
                } else if (ok && state == QStringLiteral("running")) {
                    m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryRunning);
                }
                if (!message.isEmpty()) {
                    m_statusLabel->setText(message);
                } else if (!ok) {
                    m_statusLabel->setText(tr("暂停/继续没确认，再点一次试试。"));
                }
            });
    connect(m_timeline, &PageShared::TimelineBar::primaryCancelClicked, this,
            [this] { if (m_taskBar) { m_taskBar->requestStop(); } });
    centre->addWidget(m_timeline);
    centre->addWidget(m_progress);
    centre->addWidget(m_statusLabel);
    shell.centre->setLayout(centre);

    QVBoxLayout *modelCard = nullptr;
    auto *modelCardBox = PageShared::makeParamCard(tr("模型"), this, &modelCard);
    modelCard->addLayout(PageShared::labeledRow(tr("模型"), m_modelCombo,
                                  tr("模型：默认 ViTMatte 大版，头发丝更细。")));
    ActionButton *hintButton = nullptr;
    m_modelHint = PageShared::makeModelHint(this, &hintButton);
    connect(hintButton, &ActionButton::clicked, this,
            [this] { emit openModelManagerRequested(); });
    modelCard->addWidget(m_modelHint);
    shell.rightContent->addWidget(modelCardBox);

    QVBoxLayout *frameCard = nullptr;
    auto *frameCardBox = PageShared::makeParamCard(tr("关键帧"), this, &frameCard);
    frameCard->addLayout(PageShared::labeledRow(tr("关键帧"), m_frameSpin,
                                  tr("关键帧：第几帧有问题就修第几帧，不要全片跑。")));
    shell.rightContent->addWidget(frameCardBox);

    QVBoxLayout *trimapCard = nullptr;
    auto *trimapCardBox = PageShared::makeParamCard(tr("三分图（trimap）"), this, &trimapCard);
    // 第 4 轮：三行标签只写中文短名。以前写“切分阈值（threshold，
    // ×100）”“核心腐蚀（core_erode）”，280px 的卡里标签加数字框
    // 塞不下，数字框被顶到卡外看不见。英文参数名都在下面每行的
    // 悬浮提示里（和模型下拉同一个做法），信息没丢。
    // 现在是滑条行：上面一行是标签 + 当前值，下面是细滑条，
    // 没有最小/最大值小字（v5 样子）。
    auto thresholdRow = PageShared::makeSliderRow(
        tr("切分阈值"), 0, 100, 5, 50, QString(),
        tr("切分阈值（threshold）：粗 mask 在哪切开。默认 0.5；粗 mask 太胖调高。范围 0-1。"),
        &m_threshold, nullptr,
        [](int v) { return QString::number(v / 100.0, 'f', 2); });
    trimapCard->addLayout(thresholdRow);
    auto coreErodeRow = PageShared::makeSliderRow(
        tr("核心腐蚀"), 0, 64, 1, 10, tr("px"),
        tr("核心腐蚀（core_erode）：白区往里缩的像素。默认 10；头发在粗 mask 里面就调大。范围 0-64。"),
        &m_coreErode);
    trimapCard->addLayout(coreErodeRow);
    auto outerDilateRow = PageShared::makeSliderRow(
        tr("外扩"), 0, 64, 1, 10, tr("px"),
        tr("外扩（outer_dilate）：灰带往外扩的像素。默认 10；头发松调到 32。范围 0-64。"),
        &m_outerDilate);
    trimapCard->addLayout(outerDilateRow);
    // 画笔粗细：边缘画笔 / trimap / 橡皮共用一支笔，粗细在这里调。
    auto brushRow = PageShared::makeSliderRow(
        tr("画笔粗细"), 1, 100, 1, 24, tr("px"),
        tr("画笔粗细：边缘画笔 / trimap / 橡皮的笔头半径（原图像素）。默认 24。"),
        &m_brushSlider);
    trimapCard->addLayout(brushRow);
    if (m_brushSlider) {
        connect(m_brushSlider, &QSlider::valueChanged, this, [this](int value) {
            m_viewer->setBrushRadius(value);
            PageShared::setSettingsValue("mattebox/refine/brush_radius", value);
        });
    }
    shell.rightContent->addWidget(trimapCardBox);

    QVBoxLayout *despillCard = nullptr;
    auto *despillCardBox = PageShared::makeParamCard(tr("去溢色"), this, &despillCard);
    despillCard->addWidget(m_despill);
    auto despillStrengthRow = PageShared::makeSliderRow(
        tr("去溢色强度"), 0, 100, 5, 50, QString(),
        tr("去溢色强度：0-100，默认 50；越大绿边/蓝边去得越干净，但前景颜色也越容易变灰。只在开了“去溢色”时起作用。"),
        &m_despillStrength);
    despillCard->addLayout(despillStrengthRow);
    shell.rightContent->addWidget(despillCardBox);

    QVBoxLayout *edgeCard = nullptr;
    auto *edgeCardBox = PageShared::makeParamCard(tr("边缘"), this, &edgeCard);
    auto featherRow = PageShared::makeSliderRow(
        tr("羽化"), 0, 5, 1, 0, tr("px"),
        tr("羽化：边缘向外柔和几个像素。默认 0；调大硬边不明显，但头发丝容易糊。范围 0-5。"),
        &m_feather);
    edgeCard->addLayout(featherRow);
    auto blurRow = PageShared::makeSliderRow(
        tr("模糊半径"), 0, 5, 1, 0, tr("px"),
        tr("模糊半径：把边缘 alpha 模糊几个像素。默认 0；调大能盖住锯齿，但细节会丢。范围 0-5。"),
        &m_blurRadius);
    edgeCard->addLayout(blurRow);
    auto shrinkRow = PageShared::makeSliderRow(
        tr("收缩/扩张"), -5, 5, 1, 0, tr("px"),
        tr("收缩/扩张：负数往里缩，正数往外扩。默认 0。范围 -5 到 +5。"),
        &m_shrinkExpand);
    edgeCard->addLayout(shrinkRow);
    shell.rightContent->addWidget(edgeCardBox);
    shell.rightContent->addStretch();

    connect(m_bridge, &MatteboxBridgeClient::bridgeEvent, this,
            &RefinePage::onBridgeEvent);
    connect(m_viewer, &PageShared::CompareViewer::viewChanged, this,
            &RefinePage::onViewChanged);
    connect(m_timeline, &PageShared::TimelineBar::rangeChanged, this,
            [this](int inFrame, int outFrame) {
                if (m_project) {
                    m_project->rangeIn = inFrame;
                    m_project->rangeOut = outFrame;
                }
            });
    connect(m_timeline, &PageShared::TimelineBar::frameChanged, this,
            &RefinePage::onTimelineFrameChanged);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &RefinePage::onBridgeRequestFinished);
    loadParams();
    // 参数改了就存：页面切换会销毁本页。
    // 滑条是 ScaleSlider（QSlider 的子类），信号是 QSlider::valueChanged；
    // 关键帧还是 NumberInput，走 QSpinBox::valueChanged。
    for (ScaleSlider *slider : {m_threshold, m_coreErode, m_outerDilate,
                                m_despillStrength, m_feather, m_blurRadius,
                                m_shrinkExpand}) {
        connect(slider, &QSlider::valueChanged, this, &RefinePage::saveParams);
    }
    connect(m_frameSpin, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &RefinePage::saveParams);
    // 数字框改帧号也要换画面——以前只存参数不刷新，画一笔会把
    // 旧帧遮罩存到新帧号下面，串帧。
    connect(m_frameSpin, QOverload<int>::of(&QSpinBox::valueChanged),
            this, [this](int frame) {
                m_timeline->setFrame(frame);
                updateViewerForFrame();
            });
    connect(m_despill, &QCheckBox::toggled, this, &RefinePage::saveParams);
    connect(m_modelCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &RefinePage::saveParams);
    // 切页回来重建页面时，撤销按钮按共享 project 里的备份恢复：
    // 备份路径记在 project 里就是为了不断这个。
    m_viewer->setToolEnabled(QStringLiteral("undo"),
                             !m_project->undoAlphaPath.isEmpty() &&
                                 QFile::exists(m_project->undoAlphaPath));
    m_timeline->setFrames(m_project->frames, m_project->frameDir, m_project->fps);
    m_timeline->setRange(m_project->rangeIn,
                         m_project->rangeOut < 0 ? qMax(0, m_project->frames - 1)
                                                 : m_project->rangeOut);
    m_timeline->setFrame(m_frameSpin->value());
    updateViewerForFrame();
    refreshModels();
}

void RefinePage::onToolChanged(const QString &id) {
    // 竖工具栏切模式：边缘画笔 / trimap / 橡皮画进遮罩，手形 / 放大镜
    // 是查看工具。取色笔 / 细节修复本版未接通，工具栏里是置灰的，
    // 点不到这里；万一点到了也只提示，不装样子。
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
    } else if (id == QStringLiteral("eyedropper") || id == QStringLiteral("heal")) {
        m_statusLabel->setText(tr("这个工具是 Phase 2，本版还没接通。"));
    }
}

void RefinePage::onTrimapChanged() {
    // 画笔一笔松开：把遮罩存盘（trimap_overlay_%04d.png），精修时
    // runner 叠到 trimap 上；切到这帧时 updateViewerForFrame 会读回来。
    if (m_project->outDir.isEmpty()) {
        return;
    }
    const QString path = PageShared::trimapOverlayPath(m_project->outDir,
                                                       m_frameSpin->value());
    if (!PageShared::saveTrimapOverlay(m_viewer->trimapOverlay(), path)) {
        m_statusLabel->setText(tr("遮罩存不下来：%1").arg(path));
    }
}

void RefinePage::onEyedropperPicked(const QColor &color, const QPoint &pos) {
    // 取色笔本版未接通（去溢色只认强度，不认颜色）：只把取到的颜色
    // 显示在状态栏，不发去溢色参数，不装样子。
    m_statusLabel->setText(tr("取到的颜色：R%1 G%2 B%3（位置 %4, %5），"
                              "本版去溢色只认强度，颜色还没用上。")
                               .arg(color.red()).arg(color.green())
                               .arg(color.blue()).arg(pos.x()).arg(pos.y()));
}

void RefinePage::onExportLogClicked() {
    PageShared::exportLogFor(QStringLiteral("refine"), this, m_statusLabel);
}

void RefinePage::onViewChanged(int index) {
    Q_UNUSED(index)
    updateViewerForFrame();
}

void RefinePage::onTimelineFrameChanged(int frame) {
    m_frameSpin->setValue(frame);
    updateViewerForFrame();
}

void RefinePage::updateViewerForFrame() {
    const int frame = m_frameSpin->value();
    auto frameName = [frame](const QString &stem) {
        QString name = stem;
        name.replace(QStringLiteral("%04d"),
                     QStringLiteral("%1").arg(frame, 4, 10, QLatin1Char('0')));
        return name;
    };
    auto source = QPixmap();
    if (!m_project->frameDir.isEmpty()) {
        source = QPixmap(QDir(m_project->frameDir)
                             .filePath(frameName(QStringLiteral("frame_%04d.png"))));
    }
    if (source.isNull() && !m_project->firstFramePath.isEmpty()) {
        source = QPixmap(m_project->firstFramePath);
    }
    if (!source.isNull()) {
        // 不再预缩到 960x540：查看器自己按窗口等比缩放，预缩会让
        // 画笔坐标和原图像素对不上（画布按原图尺寸换算）。
        m_viewer->setSourceImage(source);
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
    // B：那帧的 alpha。精修版（refined/alpha_XXXX.png）优先，没有就用
    // 抠像出的 alpha；都没有时 B 留空，查看器显示“还没有结果”。
    const int view = m_viewer->viewMode();
    auto patternPixmap = [frame](const QString &pattern) {
        if (pattern.isEmpty() || !pattern.contains(QStringLiteral("%04d"))) {
            return QPixmap();
        }
        QString path = pattern;
        path.replace(QStringLiteral("%04d"),
                     QStringLiteral("%1").arg(frame, 4, 10, QLatin1Char('0')));
        return QPixmap(path);
    };
    if (view == 0) {
        m_viewer->setResultImage(source, tr("原片"));
        return;
    }
    auto alpha = QPixmap();
    if (!m_project->outDir.isEmpty()) {
        alpha = QPixmap(QDir(QDir(m_project->outDir).filePath(QStringLiteral("refined")))
                            .filePath(frameName(QStringLiteral("alpha_%04d.png"))));
    }
    if (alpha.isNull()) {
        alpha = patternPixmap(m_project->alphaPattern);
    }
    if (view == 1) {
        m_viewer->setResultImage(patternPixmap(m_project->fgPattern), tr("前景"));
    } else if (view == 2) {
        m_viewer->setResultImage(alpha, tr("Alpha"));
    } else {
        // 合成：前景贴回原片上，真合成一张图。以前这里和“前景”分支
        // 一模一样（同一张前景图换了个角标），是假图。
        QPixmap fg = patternPixmap(m_project->fgPattern);
        if (!fg.isNull() && !source.isNull()) {
            QPixmap composite(source.size());
            composite.fill(Qt::transparent);
            QPainter painter(&composite);
            painter.drawPixmap(0, 0, source);
            painter.drawPixmap(0, 0, fg.scaled(source.size(), Qt::IgnoreAspectRatio,
                                               Qt::SmoothTransformation));
            painter.end();
            m_viewer->setResultImage(composite, tr("合成"));
        } else {
            m_viewer->setResultImage(fg, tr("合成"));
        }
    }
}

void RefinePage::loadParams() {
    m_frameSpin->setValue(PageShared::settingsValue("mattebox/refine/frame", 0).toInt());
    m_threshold->setValue(qRound(PageShared::settingsValue("mattebox/refine/threshold", 0.5).toDouble() * 100));
    m_coreErode->setValue(PageShared::settingsValue("mattebox/refine/core_erode", 10).toInt());
    m_outerDilate->setValue(PageShared::settingsValue("mattebox/refine/outer_dilate", 10).toInt());
    m_despill->setChecked(PageShared::settingsValue("mattebox/refine/despill", false).toBool());
    m_despillStrength->setValue(PageShared::settingsValue("mattebox/refine/despill_strength", 50).toInt());
    m_feather->setValue(PageShared::settingsValue("mattebox/refine/feather", 0).toInt());
    m_blurRadius->setValue(PageShared::settingsValue("mattebox/refine/blur_radius", 0).toInt());
    m_shrinkExpand->setValue(PageShared::settingsValue("mattebox/refine/shrink_expand", 0).toInt());
    if (m_brushSlider) {
        m_brushSlider->setValue(
            PageShared::settingsValue("mattebox/refine/brush_radius", 24).toInt());
    }
}

void RefinePage::saveParams() {
    PageShared::setSettingsValue("mattebox/refine/frame", m_frameSpin->value());
    PageShared::setSettingsValue("mattebox/refine/threshold", m_threshold->value() / 100.0);
    PageShared::setSettingsValue("mattebox/refine/core_erode", m_coreErode->value());
    PageShared::setSettingsValue("mattebox/refine/outer_dilate", m_outerDilate->value());
    PageShared::setSettingsValue("mattebox/refine/despill", m_despill->isChecked());
    PageShared::setSettingsValue("mattebox/refine/despill_strength", m_despillStrength->value());
    PageShared::setSettingsValue("mattebox/refine/feather", m_feather->value());
    PageShared::setSettingsValue("mattebox/refine/blur_radius", m_blurRadius->value());
    PageShared::setSettingsValue("mattebox/refine/shrink_expand", m_shrinkExpand->value());
    // 模型下拉是异步从桥里读的：没读回来之前 currentData 是空的，
    // 别把空字符串存进去盖掉上次选的模型。
    const QString model = m_modelCombo->currentData().toString();
    if (!model.isEmpty()) {
        PageShared::setSettingsValue("mattebox/refine/model", model);
    }
}

void RefinePage::refreshModels() {
    if (m_modelsRequest != -1) {
        return;
    }
    // 并发短查询：长任务跑着也能读模型列表（下载完立刻刷新下拉），
    // 不占 m_pendingRequest 的任务位，也不动 busy 状态。
    PageShared::sendWithRetry(this, [this] {
        if (m_modelsRequest != -1) {
            return 0;
        }
        if (!m_bridge->isRunning()) {
            return -1;  // 桥还没起来：等一下重试
        }
        m_modelsRequest =
            m_bridge->sendQueryRequest(QStringLiteral("getModelStatus"), {});
        return m_modelsRequest;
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
    // B-M8：模型列表还没读回来就点开始，以前发空模型名给桥，
    // 桥报 MODEL_UNKNOWN（空名字）。现在先提示。
    if (m_modelCombo->currentData().toString().isEmpty()) {
        m_statusLabel->setText(tr("模型列表还没读到，等一下再点精修"));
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
                              .filePath(PageShared::frameFileName(QStringLiteral("frame_%04d.png"), frame));
    const QString mask = QDir(QFileInfo(m_project->maskPath).absolutePath())
                             .filePath(PageShared::frameFileName(QStringLiteral("mask_%04d.png"), frame));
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
                            .filePath(PageShared::frameFileName(QStringLiteral("alpha_%04d.png"), frame));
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
    params[QStringLiteral("threshold")] = m_threshold->value() / 100.0;
    params[QStringLiteral("core_erode")] = m_coreErode->value();
    params[QStringLiteral("outer_dilate")] = m_outerDilate->value();
    params[QStringLiteral("despill")] = m_despill->isChecked();
    params[QStringLiteral("despill_strength")] = m_despillStrength->value();
    params[QStringLiteral("feather")] = m_feather->value();
    params[QStringLiteral("blur_radius")] = m_blurRadius->value();
    params[QStringLiteral("shrink_expand")] = m_shrinkExpand->value();
    // 画笔画过的遮罩：有就发给 runner，叠到 trimap 上；没画过就不发。
    if (!m_project->outDir.isEmpty()) {
        const QString overlayPath = PageShared::trimapOverlayPath(
            m_project->outDir, frame);
        if (QFile::exists(overlayPath)) {
            params[QStringLiteral("trimap_overlay")] = overlayPath;
        }
    }
    m_pendingAction = QStringLiteral("refine");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("vitmatteRefine"), params,
                                             600000);
    if (m_pendingRequest != -1) {
        setBusy(true);
    }
}

void RefinePage::onUndoClicked() {
    // B-M7：任务进行中（m_pendingRequest != -1）撤销/重置会和跑着的
    // 任务抢同一个 alpha 文件——直接返回并提示，等任务跑完再点。
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("任务还在跑，等它跑完再点撤销"));
        return;
    }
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
    m_viewer->setToolEnabled(QStringLiteral("undo"), false);
    m_statusLabel->setText(tr("已撤销这帧的精修"));
}

void RefinePage::onResetClicked() {
    // B-M7：任务进行中禁用重置（同 onUndoClicked）。
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("任务还在跑，等它跑完再点重置"));
        return;
    }
    // B18：以前只重置几个 spin 值，不删任何文件，文档却写“清空这帧
    // 的精修结果”——是假话。现在真删这帧的精修 alpha 和它的备份。
    const int frame = m_frameSpin->value();
    const QString out = QDir(QDir(m_project->outDir).filePath(QStringLiteral("refined")))
                            .filePath(PageShared::frameFileName(QStringLiteral("alpha_%04d.png"), frame));
    bool deleted = false;
    if (QFile::exists(out)) {
        deleted = QFile::remove(out);
    }
    // B-M7：以前这里删的是 m_project->undoAlphaPath——那是“最后一次
    // 精修那帧”的备份，不一定是当前帧，点“重置这帧”会删掉别的帧的
    // 撤销备份。现在只删当前帧自己的备份（out + ".bak"），别的帧不动。
    const QString ownBackup = out + QStringLiteral(".bak");
    if (QFile::exists(ownBackup)) {
        QFile::remove(ownBackup);
        if (m_project->undoAlphaPath == ownBackup) {
            m_project->undoAlphaPath.clear();
        }
    }
    m_viewer->setToolEnabled(QStringLiteral("undo"), false);
    m_threshold->setValue(50);  // ×100：50 表示 0.50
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
    // B-M6：把前景序列也传过去——despilled 图要进导出，桥按帧号把
    // 去溢色后的前景合并进 refined_merged/fg_%04d.png。
    params[QStringLiteral("fg_pattern")] = m_project->fgPattern;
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
    // 对这帧精修在时间轴行最右（绿色主按钮），跑起来禁用它；
    // 撤销/重置/应用到导出在竖工具栏里，一起禁用，别让它们和跑着的
    // 任务抢同一个 alpha 文件。停止是主按钮旁边的“取消”。
    m_timeline->setPrimaryEnabled(!busy);
    m_timeline->setPrimaryState(busy ? PageShared::TimelineBar::PrimaryRunning
                                     : PageShared::TimelineBar::PrimaryIdle);
    m_viewer->setToolEnabled(QStringLiteral("undo"),
                             !busy && !m_project->undoAlphaPath.isEmpty() &&
                                 QFile::exists(m_project->undoAlphaPath));
    m_viewer->setToolEnabled(QStringLiteral("reset"), !busy);
    m_viewer->setToolEnabled(QStringLiteral("apply"), !busy);
    if (busy) {
        // B-L3：开始精修时进度条置不定进度，跑完在 onBridgeRequestFinished 里置 100。
        m_progress->setPendingText(tr("处理中…"));
        m_progress->setProgress(0, 0);
        m_statusLabel->setText(tr("正在精修这帧…"));
    } else {
        m_progress->setPendingText(QString());
        m_progress->setProgress(0, 100);
        m_statusLabel->setText(tr("就绪"));
    }
}

void RefinePage::onBridgeEvent(const QString &name, const QJsonObject &data) {
    // B-L3：接桥的 taskProgress 事件。ViTMatte runner 发 PROGRESS 0 1 / 1 1，
    // 桥转成 percent 0 / 100；中间 setBusy 已经把进度条置成不定进度。
    if (name != QStringLiteral("taskProgress")) {
        return;
    }
    if (m_pendingRequest == -1 ||
        (m_pendingAction != QStringLiteral("refine") &&
         m_pendingAction != QStringLiteral("applyRefined"))) {
        return;
    }
    const double percent = data.value(QStringLiteral("percent")).toDouble(-1);
    if (percent >= 0) {
        m_progress->setProgress(qBound(0, static_cast<int>(percent), 100), 100);
    }
}

void RefinePage::onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload) {
    if (id == m_modelsRequest) {
        m_modelsRequest = -1;
        if (!ok) {
            MatteBoxErrorLog::recordError(QStringLiteral("refine"),
                                         tr("读模型列表"), payload);
        }
        if (ok) {
            const QJsonArray models = payload.value(QStringLiteral("models")).toArray();
            const QString saved = PageShared::settingsValue("mattebox/refine/model",
                                                 "vitmatte_base").toString();
            // CC 2026-12-10 确认：下拉只列已下载的模型。一个都没装时
            // 显示提示行（不是模型条目），“对这帧精修”也禁用。
            const int installedCount = PageShared::applyInstalledModels(
                m_modelCombo, models, QStringLiteral("vitmatte"), saved, m_modelHint);
            if (m_pendingRequest == -1) {
                m_timeline->setPrimaryEnabled(installedCount > 0);
                m_timeline->setPrimaryStartToolTip(
                    installedCount > 0
                        ? tr("用 ViTMatte 精修选中的关键帧。")
                        : tr("还不能开始：没装精修模型。先点上方“打开模型管理”下载 ViTMatte。"));
            }
        }
        return;
    }
    if (id != m_pendingRequest) {
        return;
    }
    m_pendingRequest = -1;
    setBusy(false);
    if (m_pendingAction == QStringLiteral("applyRefined")) {
        if (!ok) {
            if (payload.value(QStringLiteral("code")).toString() ==
                QStringLiteral("TASK_STOPPED")) {
                m_statusLabel->setText(tr("已停止：应用精修没跑完"));
                return;
            }
            MatteBoxErrorLog::recordError(QStringLiteral("refine"),
                                         tr("应用到导出"), payload);
            m_statusLabel->setText(tr("应用精修失败：") + PageShared::bridgeErrorText(payload));
            return;
        }
        m_progress->setProgress(100, 100);
        // B1：导出页从此用合并后的 alpha 序列（精修过的帧是精修版，
        // 没修过的仍是抠像原版），不是只改了 refined/ 里那几帧。
        m_project->alphaPattern = payload.value(QStringLiteral("alpha_pattern")).toString();
        // B-M6：桥把去溢色后的前景也合并了，导出页改用合并后的前景序列。
        const QString fgPattern = payload.value(QStringLiteral("fg_pattern")).toString();
        if (!fgPattern.isEmpty()) {
            m_project->fgPattern = fgPattern;
        }
        // B-M3：过期的旧精修（换截取范围重抠后，旧精修文件比新 alpha 还旧）
        // 不采用，数量写出来，别让用户以为都用上了。
        const int stale = payload.value(QStringLiteral("stale_frames")).toInt();
        const int despilled = payload.value(QStringLiteral("despilled_frames")).toInt();
        QString msg = tr("已应用到导出：共 %1 帧，其中精修过 %2 帧，去导出页导出即可。")
                          .arg(payload.value(QStringLiteral("frames")).toInt())
                          .arg(payload.value(QStringLiteral("refined_frames")).toInt());
        if (stale > 0) {
            msg += tr("\n有 %1 帧是上一轮抠像的旧精修（重抠后已过期），没采用，重新精修那几帧再点一次。").arg(stale);
        }
        if (despilled > 0) {
            msg += tr("\n其中 %1 帧用了去溢色后的前景。").arg(despilled);
        }
        m_statusLabel->setText(msg);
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
        m_statusLabel->setText(tr("精修失败：") + PageShared::bridgeErrorText(payload));
        return;
    }
    m_progress->setProgress(100, 100);
    m_project->lastAlphaPath = payload.value(QStringLiteral("alpha")).toString();
    // 撤销只在精修前备过份时才可用：备份是 onRefineClicked 里拷的旧 alpha，
    // 这里不要再把新 alpha 拷成 .bak（以前就是这么干的，撤销等于没撤）。
    m_viewer->setToolEnabled(QStringLiteral("undo"),
                             !m_project->undoAlphaPath.isEmpty() &&
                                 QFile::exists(m_project->undoAlphaPath));
    QString done = tr("精修完成：%1，未知带宽 %2px。\n修完点“应用到导出”，导出才会用精修版。")
                       .arg(m_project->lastAlphaPath)
                       .arg(payload.value(QStringLiteral("trimap_band")).toInt());
    const QString despilled = payload.value(QStringLiteral("despilled_image")).toString();
    if (!despilled.isEmpty()) {
        done += tr("\n去溢色后的关键帧：%1").arg(despilled);
    }
    m_statusLabel->setText(done);
    updateViewerForFrame();
}

