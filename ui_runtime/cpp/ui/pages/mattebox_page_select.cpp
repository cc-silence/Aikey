// 粗选页实现：第一帧打点，SAM2 跟踪出 mask。

#include "mattebox_page_select.h"
#include "mattebox_page_utils.h"
#include "mattebox_param_card.h"
#include "mattebox_model_select.h"
#include "mattebox_page_shell.h"
#include "mattebox_task_bar.h"
#include "mattebox_tool_bar.h"

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../controls/action_button.h"
#include <QAction>
#include "../controls/check_box.h"
#include "../controls/number_input.h"
#include "../controls/option_select.h"
#include "../controls/scale_slider.h"
#include "../theme/theme.h"
#include "../windows/mattebox_shortcuts.h"
#include <QDir>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QPixmap>
#include <QShowEvent>
#include <QKeySequence>
#include <QList>
#include <QPoint>
#include <QShortcut>
#include <QtMath>
#include <QVBoxLayout>

// ------------------------------------------------------------------ 粗选页
SelectPage::SelectPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project) {
    // 控件先建好，布局在文件后面（mainLayout 那块）再排。
    m_preview = new PageShared::CompareViewer(this);
    m_preview->setClickable(true);  // 打点：工具栏里前景点/背景点切换
    m_preview->setToolTip(tr("打点：先在右边竖工具栏里选前景点（⊕）或背景点（⊖），"
                             "再在画面上点一下就落点（左键按选的打，右键打另一种）。"
                             "跟丢了在丢的那帧补点。"));
    m_modelCombo = new OptionSelect(this);
    m_modelCombo->setToolTip(tr("模型：SAM2 各档。默认 base_plus（平衡，5060 Ti 推荐）。"));
    m_pointsList = new QListWidget(this);
    // 打点列表：模板里没有现成的列表控件（FileTree/FileTable
    // 都是文件专用，MenuList 是菜单专用），所以留着 QListWidget，
    // 但按模板 FileTable 的做法跟主题走：去边框、去网格感、
    // 调色板用 Theme::palette（选中色、文字色都跟模板一致），
    // 滑条本来就走全局模板 ScrollStyle。不手写 QSS。
    m_pointsList->setFrameShape(QFrame::NoFrame);
    m_pointsList->setPalette(Theme::palette(m_pointsList));
    m_pointsList->viewport()->setPalette(Theme::palette(m_pointsList->viewport()));
    m_pointsList->setToolTip(tr("已打的点：绿=前景，红=背景。点一下选中，工具栏里“删选中点”删它。"));
    m_boxX1 = new NumberInput(this);
    m_boxX1->setRange(0, 100000);
    m_boxY1 = new NumberInput(this);
    m_boxY1->setRange(0, 100000);
    m_boxX2 = new NumberInput(this);
    m_boxX2->setRange(0, 100000);
    m_boxY2 = new NumberInput(this);
    m_boxY2->setRange(0, 100000);
    // 打点帧：跟丢了在丢的那帧补点（B18）。以前 frame_idx 写死 0，
    // 所有点都打在第 0 帧，文档却写“在丢的那帧补一个点”，做不到。
    m_frameSpin = new NumberInput(this);
    m_frameSpin->setRange(0, 1000000);
    m_frameSpin->setToolTip(tr("打点帧：第几帧有问题就在第几帧补点。改了它预览会切到那帧。"));
    // 阈值是小数（-10 到 10）：滑条在下面“跟踪参数”卡里用公用滑条行
    // makeSliderRow 建（+ 格式回调显示 v/100.0），不再用 NumberInput
    // ×100 那套换算（粗选/精修两页各写一份是重复代码）。
    m_fillHole = new CheckBox(tr("填洞（fill_hole）"), this);
    m_fillHole->setToolTip(tr("填洞：mask 里的小洞自动填上。默认开。"));
    m_nonOverlap = new CheckBox(tr("多目标不重叠"), this);  // 第 4 轮：英文名太长，框被顶出卡外；英文名放悬浮提示里。
    m_nonOverlap->setToolTip(tr("多目标不重叠（non_overlap_masks）：两个目标的 mask 不互相盖。Phase 2 接入，本版先置灰。"));
    m_nonOverlap->setEnabled(false);
    m_directionCombo = new OptionSelect(this);
    m_directionCombo->addItems({tr("双向"), tr("向前"), tr("向后")});
    // A-L2：以前 tooltip 前后矛盾（“默认双向”又说“本版只向前”）——
    // 第 27 轮修了 A-S2 之后，runner 打点帧>0 时向前跑一遍、再反向
    // 跑一遍，本版就是双向；方向选择本身还是 Phase 2 的事，先置灰。
    m_directionCombo->setToolTip(tr("跟踪方向：本版打点帧向前后都传（双向）。方向选择是 Phase 2 的事，先置灰。"));
    m_directionCombo->setEnabled(false);

    // 状态 label 要先建：任务栏（停止 + 导出日志）要往它上面写字。
    m_statusLabel = new QLabel(tr("就绪：先导入视频，再来打点"), this);
    // 第 3 轮：左上那行横向工具栏（开始跟踪 / 重置 / 停止 / 导出日志）
    // 整个拿掉，抠像页 v5 也是这么做的。开始按钮在时间轴行最右
    // （绿色“▶ 开始跟踪”），停止是它旁边的“取消”，导出日志在查看器
    // 顶栏最右；MatteTaskBar 只留逻辑（不占布局、不显示），“取消”
    // 调它的 requestStop() 走同一条停止协议。重置在竖工具栏里。
    m_taskBar = new MatteTaskBar(m_bridge, QStringLiteral("select"),
                                 m_statusLabel, this);
    m_taskBar->setVisible(false);

    // 竖工具栏（悬浮在查看器画面右侧）：打点是最常用的核心操作，
    // 必须在工具栏里一点就切换，不用跑到右边面板去找（CC 2026-12-11
    // 要求）。前景点 / 背景点是两个按钮（⊕ / ⊖，一眼分得清），
    // 选中哪个、画面上左键就打哪种点，右键打另一种；框选 / 手形 /
    // 放大镜是切换类工具；删选中点 / 清空点 / 开始跟踪 / 重置是
    // 一次性动作。画笔不在这里：桥的 sam2Track 只接点/框，
    // 画笔修 mask 是精修页的功能，粗选页先打点。
    // 以前只有一个“点选”（准星图标，看不出是打点），加前景点又在
    // 面板里重复放了一份，两边长得不一样还干同一件事——都改掉：
    // 打点只在工具栏，面板只留点列表（看坐标）和框选四格。
    m_preview->setTools({
        {QStringLiteral("point-fg"), QStringLiteral("circle-plus"),
         tr("前景点"), tr("前景点：点一下在画面上打前景点（绿点）。"
                         "左键按这个打，右键打背景点。"),
         QString(), true, true},
        {QStringLiteral("point-bg"), QStringLiteral("circle-minus"),
         tr("背景点"), tr("背景点：点一下在画面上打背景点（红点）。"
                         "左键按这个打，右键打前景点。"),
         QString(), true, true},
        {QStringLiteral("marquee"), QStringLiteral("marquee"),
         tr("框选"), tr("在图上拖一个框，框住要抠的人；框的坐标填进下面“框选”四格。"),
         QString(), true, true},
        {QStringLiteral("hand"), QStringLiteral("hand"),
         tr("手形"), tr("拖动平移画面（只在固定缩放时有效）。"),
         QString(), true, true},
        {QStringLiteral("zoom"), QStringLiteral("zoom"),
         tr("放大镜"), tr("左键放大一档，右键缩小一档。"),
         QString(), true, true},
        {QStringLiteral("delete-point"), QStringLiteral("trash"),
         tr("删选中点"), tr("删掉点列表里选中的那一个点（只删一个，不清空）。"),
         QString(), true, false},
        {QStringLiteral("clear-points"), QStringLiteral("x"),
         tr("清空点"), tr("清空已打的全部点和框。"),
         QString(), true, false},
        {QStringLiteral("track"), QStringLiteral("play"),
         tr("开始跟踪"), tr("用已打的点/框跑全片跟踪，出硬 mask。"),
         QStringLiteral("Ctrl+R"), true, false},
        {QStringLiteral("reset"), QStringLiteral("rotate-ccw"),
         tr("重置"), tr("清空已打的点和框，恢复默认参数。"),
         QString(), true, false},
    });
    connect(m_preview, &PageShared::CompareViewer::toolActivated, this,
            [this](const QString &id) {
                if (id == QStringLiteral("delete-point")) {
                    onDeletePointClicked();
                } else if (id == QStringLiteral("clear-points")) {
                    onClearPointsClicked();
                } else if (id == QStringLiteral("track")) {
                    onTrackClicked();
                } else if (id == QStringLiteral("reset")) {
                    onResetClicked();
                }
            });
    connect(m_preview, &PageShared::CompareViewer::currentToolChanged, this,
            &SelectPage::onToolChanged);
    // setTools 末尾默认选中第一项时发的 currentToolChanged 在上面
    // connect 之前就丢了：现在默认是前景点、画布默认也是 ToolSelect，
    // 碰巧能用；这里手动补一次，免得以后改默认工具又悄悄丢。
    onToolChanged(m_preview->currentTool());
    connect(m_preview, &PageShared::CompareViewer::marqueeSelected, this,
            &SelectPage::onMarqueeSelected);
    m_preview->setPreviewSwitchVisible(true);  // 预览切换：原片 / 前景 / Alpha / 合成，看 mask
    m_preview->setExportLogVisible(true);      // 导出日志在顶栏最右
    connect(m_preview, &PageShared::CompareViewer::exportLogClicked, this,
            &SelectPage::onExportLogClicked);
    // 拖文件到大画面上：主窗口接住，切到导入页导入（别页里自己导）。
    connect(m_preview, &PageShared::CompareViewer::fileDropped, this,
            [this](const QStringList &paths) { emit importFileRequested(paths); });

    // 界面重设计：中间大画面打点 + 底部时间轴，右边卡片放参数。
    // 打点画布是 CompareViewer（单窗口看原片打点；上面视图切到
    // “前景/Alpha/合成”时看跟踪出的 mask，见 onViewChanged）。
    // 骨架是公用的 makePageShell（中间 + 右边 280px 参数区），别各写一份。
    PageShared::PageShell shell = PageShared::makePageShell(this);
    auto *centre = new QVBoxLayout();
    centre->setSpacing(8);
    centre->addWidget(m_preview, 1);
    m_timeline = new PageShared::TimelineBar(this);
    m_timeline->setPrimaryLabels(tr("▶ 开始跟踪"),
        tr("用已打的点/框跑全片跟踪，出硬 mask。"),
        tr("❚❚ 暂停"), tr("暂停跟踪：runner 先停住不动，点“继续”接着跑，不用重头来。"),
        tr("▶ 继续"), tr("继续跟踪：从暂停的地方接着跑。"),
        tr("✕ 取消"), tr("取消跟踪：停掉当前任务，导航解开，能切页。"));
    m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryIdle);
    connect(m_timeline, &PageShared::TimelineBar::primaryStartClicked, this,
            &SelectPage::onTrackClicked);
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
    centre->addWidget(m_statusLabel);
    shell.centre->setLayout(centre);

    QVBoxLayout *modelCard = nullptr;
    auto *modelCardBox = PageShared::makeParamCard(tr("模型"), this, &modelCard);
    modelCard->addLayout(PageShared::labeledRow(tr("模型"), m_modelCombo,
                                 tr("模型：SAM2 各档。默认 base_plus（平衡，5060 Ti 推荐）。")));
    ActionButton *hintButton = nullptr;
    m_modelHint = PageShared::makeModelHint(this, &hintButton);
    connect(hintButton, &ActionButton::clicked, this,
            [this] { emit openModelManagerRequested(); });
    modelCard->addWidget(m_modelHint);
    shell.rightContent->addWidget(modelCardBox);

    QVBoxLayout *pointCard = nullptr;
    auto *pointCardBox = PageShared::makeParamCard(tr("打点 / 框选"), this, &pointCard);
    pointCard->addLayout(PageShared::labeledRow(tr("打点帧"), m_frameSpin,
                                 tr("打点帧：第几帧有问题就在第几帧补点。改了它预览会切到那帧。")));
    pointCard->addWidget(m_pointsList);
    // 点坐标不用再输一遍：点列表里每行都写着“前景 (x, y)”/“背景 (x, y)”，
    // 打点只在画面上点、删点只在工具栏（CC 2026-12-11：不要两处干
    // 同一件事）。以前这里的“点坐标 X/Y + 加前景点/删选中点/清空点”
    // 三个按钮和工具栏重复，已拿掉。
    pointCard->addLayout(PageShared::labeledRow(tr("框选 x1"), m_boxX1,
                                 tr("框选左上角 X（原图像素）。图上拖框也能填这里。")));
    pointCard->addLayout(PageShared::labeledRow(tr("框选 y1"), m_boxY1,
                                 tr("框选左上角 Y（原图像素）。")));
    pointCard->addLayout(PageShared::labeledRow(tr("框选 x2"), m_boxX2,
                                 tr("框选右下角 X（原图像素）。")));
    pointCard->addLayout(PageShared::labeledRow(tr("框选 y2"), m_boxY2,
                                 tr("框选右下角 Y（原图像素）。")));
    shell.rightContent->addWidget(pointCardBox);

    QVBoxLayout *paramCard = nullptr;
    auto *paramCardBox = PageShared::makeParamCard(tr("跟踪参数"), this, &paramCard);
    // 阈值是小数（-10 到 10）：公用滑条行 + 格式回调显示 v/100.0。
    QLayout *thresholdRow = PageShared::makeSliderRow(
        tr("mask 阈值"), -1000, 1000, 5, 0, QString(),
        tr("mask 阈值（threshold）：SAM2 logits 大于它才算前景。默认 0.0；mask 太胖调高。范围 -10 到 10。"),
        &m_threshold, nullptr,
        [](int v) { return QString::number(v / 100.0, 'f', 2); });
    paramCard->addLayout(thresholdRow);
    // 两个复选框各占一行：并排时“多目标不重叠（non_overlap_masks）”
    // 太长，280 像素卡片放不下，截图里只剩“多目”几个字。
    paramCard->addWidget(m_fillHole);
    paramCard->addWidget(m_nonOverlap);
    paramCard->addLayout(PageShared::labeledRow(tr("跟踪方向"), m_directionCombo,
                                 tr("跟踪方向：本版打点帧向前后都传（双向）。方向选择是 Phase 2 的事，先置灰。")));
    shell.rightContent->addWidget(paramCardBox);
    shell.rightContent->addStretch();

    connect(m_frameSpin, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SelectPage::onFrameChanged);
    connect(m_preview, &PageShared::CompareViewer::pointClicked, this,
            &SelectPage::onPointClicked);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &SelectPage::onBridgeRequestFinished);
    connect(m_preview, &PageShared::CompareViewer::viewChanged, this,
            &SelectPage::onViewChanged);
    connect(m_timeline, &PageShared::TimelineBar::rangeChanged, this,
            [this](int inFrame, int outFrame) {
                if (m_project) {
                    m_project->rangeIn = inFrame;
                    m_project->rangeOut = outFrame;
                }
            });
    connect(m_timeline, &PageShared::TimelineBar::frameChanged, this,
            &SelectPage::onTimelineFrameChanged);
    // 开始跟踪的快捷键走登记表（MatteboxShortcuts::sequence("track")，
    // 默认 Ctrl+R），不硬编码；“开始跟踪”按钮在时间轴行最右。
    auto *shortcut = new QShortcut(
        MatteboxShortcuts::sequence(QStringLiteral("track")), this);
    connect(shortcut, &QShortcut::activated, this, &SelectPage::onTrackClicked);
    loadParams();
    loadPoints();
    // 参数和框坐标改了就存：页面切换会销毁本页，不存就丢了。
    connect(m_frameSpin, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SelectPage::saveParams);
    connect(m_threshold, &QSlider::valueChanged,
            this, &SelectPage::saveParams);
    connect(m_fillHole, &QCheckBox::toggled, this, &SelectPage::saveParams);
    connect(m_nonOverlap, &QCheckBox::toggled, this, &SelectPage::saveParams);
    connect(m_directionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SelectPage::saveParams);
    connect(m_modelCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SelectPage::saveParams);
    for (NumberInput *box : {m_boxX1, m_boxY1, m_boxX2, m_boxY2}) {
        connect(box, QOverload<int>::of(&QSpinBox::valueChanged),
                this, &SelectPage::saveParams);
    }
    m_timeline->setFrames(m_project->frames, m_project->frameDir, m_project->fps);
    m_timeline->setRange(m_project->rangeIn,
                         m_project->rangeOut < 0 ? qMax(0, m_project->frames - 1)
                                                 : m_project->rangeOut);
    // 粗选页打点用单窗口看原片（A/B 擦除是抠像/精修页的默认；
    // 粗选页上面视图切到 mask 时 onViewChanged 会自己切回擦除）。
    m_preview->setMode(PageShared::CompareViewer::Single);
    refreshModels();
    if (!m_project->firstFramePath.isEmpty()) {
        const QPixmap pix(m_project->firstFramePath);
        if (!pix.isNull()) {
            m_preview->setPreviewPixmap(pix.scaled(960, 540, Qt::KeepAspectRatio,
                                                   Qt::SmoothTransformation));
            // A-S3：setImageSize 必须取帧图实际像素尺寸——代理模式下
            // 帧图是半尺寸（比如 960x540），原片是 1920x1080；以前
            // 传原片宽高，点按原片坐标换算，打点全错位一半。
            // 没缩过的首帧图和原片一样大时，两者一致，不影响。
            m_preview->setImageSize(pix.size());
        }
    }
}

void SelectPage::loadParams() {
    m_frameSpin->setValue(PageShared::settingsValue("mattebox/sam/frame_idx", 0).toInt());
    m_threshold->setValue(qRound(PageShared::settingsValue("mattebox/sam/threshold", 0.0).toDouble() * 100));
    m_fillHole->setChecked(PageShared::settingsValue("mattebox/sam/fill_hole", true).toBool());
    m_nonOverlap->setChecked(PageShared::settingsValue("mattebox/sam/non_overlap", true).toBool());
    m_directionCombo->setCurrentIndex(
        PageShared::settingsValue("mattebox/sam/direction", 0).toInt());
    m_boxX1->setValue(PageShared::settingsValue("mattebox/sam/box_x1", 0).toInt());
    m_boxY1->setValue(PageShared::settingsValue("mattebox/sam/box_y1", 0).toInt());
    m_boxX2->setValue(PageShared::settingsValue("mattebox/sam/box_x2", 0).toInt());
    m_boxY2->setValue(PageShared::settingsValue("mattebox/sam/box_y2", 0).toInt());
}

void SelectPage::saveParams() {
    PageShared::setSettingsValue("mattebox/sam/frame_idx", m_frameSpin->value());
    PageShared::setSettingsValue("mattebox/sam/threshold", m_threshold->value() / 100.0);
    PageShared::setSettingsValue("mattebox/sam/fill_hole", m_fillHole->isChecked());
    PageShared::setSettingsValue("mattebox/sam/non_overlap", m_nonOverlap->isChecked());
    PageShared::setSettingsValue("mattebox/sam/direction", m_directionCombo->currentIndex());
    // 模型下拉是异步从桥里读的：没读回来之前 currentData 是空的，
    // 别把空字符串存进去盖掉上次选的模型。
    const QString model = m_modelCombo->currentData().toString();
    if (!model.isEmpty()) {
        PageShared::setSettingsValue("mattebox/sam/model", model);
    }
    PageShared::setSettingsValue("mattebox/sam/box_x1", m_boxX1->value());
    PageShared::setSettingsValue("mattebox/sam/box_y1", m_boxY1->value());
    PageShared::setSettingsValue("mattebox/sam/box_x2", m_boxX2->value());
    PageShared::setSettingsValue("mattebox/sam/box_y2", m_boxY2->value());
}

// 打点持久化：页面切换会销毁本页，点存在 settings 里，下次打开还原。
// 格式："x,y;x,y"，前景和背景各存一串。
void SelectPage::savePoints() {
    auto encode = [](const QList<QPoint> &pts) {
        QStringList parts;
        for (const QPoint &p : pts) {
            parts.append(QStringLiteral("%1,%2").arg(p.x()).arg(p.y()));
        }
        return parts.join(QStringLiteral(";"));
    };
    PageShared::setSettingsValue("mattebox/sam/fg_points", encode(m_fgPoints));
    PageShared::setSettingsValue("mattebox/sam/bg_points", encode(m_bgPoints));
}

void SelectPage::loadPoints() {
    auto decode = [](const QString &s, QList<QPoint> *out) {
        if (s.isEmpty()) {
            return;
        }
        for (const QString &part : s.split(QStringLiteral(";"))) {
            const QStringList xy = part.split(QStringLiteral(","));
            if (xy.size() == 2) {
                out->append(QPoint(xy[0].toInt(), xy[1].toInt()));
            }
        }
    };
    decode(PageShared::settingsValue("mattebox/sam/fg_points", QString()).toString(), &m_fgPoints);
    decode(PageShared::settingsValue("mattebox/sam/bg_points", QString()).toString(), &m_bgPoints);
    for (const QPoint &p : m_fgPoints) {
        auto *item = new QListWidgetItem(QStringLiteral("前景 (%1, %2)").arg(p.x()).arg(p.y()));
        item->setData(Qt::UserRole, true);
        m_pointsList->addItem(item);
    }
    for (const QPoint &p : m_bgPoints) {
        auto *item = new QListWidgetItem(QStringLiteral("背景 (%1, %2)").arg(p.x()).arg(p.y()));
        item->setData(Qt::UserRole, false);
        m_pointsList->addItem(item);
    }
    m_preview->setPoints(m_fgPoints, m_bgPoints);
}

void SelectPage::refreshModels() {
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

void SelectPage::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    // R13-1：打点帧是截取段里的相对帧号（0 = 截取段第一帧），上限是
    // 解出来的帧数，不是 1000000——以前旋钮能拨到不存在的帧号，
    // 点“开始跟踪”就一路发到 SAM2 里才炸，报错还是英文 traceback。
    // 截了范围时提示里写清偏移，免得用户按原片帧号找帧。
    if (m_project->frames > 0) {
        m_frameSpin->setMaximum(m_project->frames - 1);
    }
    QString tip = tr("打点帧：第几帧有问题就在第几帧补点。改了它预览会切到那帧。");
    if (m_project->startFrame > 0) {
        tip += tr("注意：这段是从原片第 %1 帧开始截的，帧号从 0 开始数——"
                  "第 0 帧就是原片第 %1 帧。")
                   .arg(m_project->startFrame);
    }
    m_frameSpin->setToolTip(tip);
}

void SelectPage::onTimelineFrameChanged(int frame) {
    m_frameSpin->setValue(frame);
    onFrameChanged(frame);
}

void SelectPage::onViewChanged(int index) {
    if (index == 0) {
        // 回到原片：B 清掉，只看单窗口原片打点。
        m_preview->setResultImage(QPixmap(), tr("原片"));
        m_preview->setMode(PageShared::CompareViewer::Single);
        onFrameChanged(m_frameSpin->value());
        return;
    }
    // 视图切到前景/Alpha/合成：看跟踪出的 mask。没跑出 mask 时
    // 状态栏明说，别画一张假 mask。
    if (m_project->maskPath.isEmpty()) {
        m_statusLabel->setText(tr("还没有 mask：先点“开始跟踪”"));
        return;
    }
    const int frame = m_frameSpin->value();
    QString name = QStringLiteral("mask_%04d.png");
    name.replace(QStringLiteral("%04d"),
                 QStringLiteral("%1").arg(frame, 4, 10, QLatin1Char('0')));
    const QString path = QDir(QFileInfo(m_project->maskPath).absolutePath())
                             .filePath(name);
    const QPixmap pix(path);
    if (pix.isNull()) {
        m_statusLabel->setText(tr("第 %1 帧还没有 mask").arg(frame));
        return;
    }
    m_preview->setResultImage(pix.scaled(960, 540, Qt::KeepAspectRatio,
                                         Qt::SmoothTransformation),
                              tr("mask"));
    m_preview->setMode(PageShared::CompareViewer::WipeCompare);
}

void SelectPage::onFrameChanged(int frame) {
    // 打点帧变了，预览切到那帧（帧文件夹里 frame_%04d.png）。
    // 以前没有帧选择器，所有点都只能打在第 0 帧。
    if (m_project->frameDir.isEmpty()) {
        return;
    }
    QString name = QStringLiteral("frame_%04d.png");
    name.replace(QStringLiteral("%04d"),
                 QStringLiteral("%1").arg(frame, 4, 10, QLatin1Char('0')));
    const QString path = QDir(m_project->frameDir).filePath(name);
    const QPixmap pix(path);
    if (!pix.isNull()) {
        m_preview->setPreviewPixmap(pix.scaled(960, 540, Qt::KeepAspectRatio,
                                               Qt::SmoothTransformation));
        // A-S3：同上，帧图实际尺寸（代理时半尺寸），不用原片宽高。
        m_preview->setImageSize(pix.size());
    }
}

void SelectPage::onPointClicked(const QPoint &pos, bool foreground) {
    // 第三轮：跟踪跑着时打的点不会进这次跟踪（参数已发出），
    // 以前照样落点存盘，用户以为新点算进去了。忙时拦下讲清楚。
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("正在跟踪：这次用的还是开始前打的点，等跑完再改点"));
        return;
    }
    if (foreground) {
        m_fgPoints.append(pos);
    } else {
        m_bgPoints.append(pos);
    }
    m_preview->setPoints(m_fgPoints, m_bgPoints);
    auto *item = new QListWidgetItem(QStringLiteral("%1 (%2, %3)")
                              .arg(foreground ? tr("前景") : tr("背景"))
                              .arg(pos.x())
                              .arg(pos.y()));
    item->setData(Qt::UserRole, foreground);
    m_pointsList->addItem(item);
    savePoints();  // 切页会销毁本页，打了点就存
}

void SelectPage::onDeletePointClicked() {
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("正在跟踪，等跑完再删点"));
        return;
    }
    // 删选中点：列表按点击顺序排，前景背景交错。按这一项存的极性
    // 数它在同极性里排第几，再删对应那串——以前假设前半全是前景，
    // 先打背景再打前景时删第 1 行会删错成前景点。
    const int row = m_pointsList->currentRow();
    if (row < 0) {
        m_statusLabel->setText(tr("先在点列表里选中一个点再删"));
        return;
    }
    const bool foreground = m_pointsList->item(row)->data(Qt::UserRole).toBool();
    int index = 0;
    for (int i = 0; i < row; ++i) {
        if (m_pointsList->item(i)->data(Qt::UserRole).toBool() == foreground) {
            ++index;
        }
    }
    QList<QPoint> &points = foreground ? m_fgPoints : m_bgPoints;
    if (index < points.size()) {
        points.removeAt(index);
    }
    delete m_pointsList->takeItem(row);
    m_preview->setPoints(m_fgPoints, m_bgPoints);
    savePoints();
}

void SelectPage::onExportLogClicked() {
    PageShared::exportLogFor(QStringLiteral("select"), this, m_statusLabel);
}

void SelectPage::onToolChanged(const QString &id) {
    // 竖工具栏切模式：前景点 / 背景点都是打点（画布模式一样），
    // 区别只在极性——左键按当前选的打；框选 = 图上拖框，
    // 手形 = 平移，放大镜 = 点一下放大一档。切了极性就在状态栏
    // 写清当前打哪种点，工具栏里蓝高亮的那个按钮也一眼看得出。
    if (id == QStringLiteral("point-fg")) {
        m_preview->setToolMode(PageShared::CompareViewer::ToolSelect);
        m_preview->setPointForeground(true);
        m_statusLabel->setText(tr("当前打前景点：在画面上点一下落绿点（右键打背景点）"));
    } else if (id == QStringLiteral("point-bg")) {
        m_preview->setToolMode(PageShared::CompareViewer::ToolSelect);
        m_preview->setPointForeground(false);
        m_statusLabel->setText(tr("当前打背景点：在画面上点一下落红点（右键打前景点）"));
    } else if (id == QStringLiteral("marquee")) {
        m_preview->setToolMode(PageShared::CompareViewer::ToolMarquee);
        m_statusLabel->setText(tr("当前框选：在画面上拖一个框圈住人"));
    } else if (id == QStringLiteral("hand")) {
        m_preview->setToolMode(PageShared::CompareViewer::ToolHand);
        m_statusLabel->setText(tr("当前手形：拖动平移画面（只在固定缩放时有效）"));
    } else if (id == QStringLiteral("zoom")) {
        m_preview->setToolMode(PageShared::CompareViewer::ToolZoom);
        m_statusLabel->setText(tr("当前放大镜：左键放大一档，右键缩小一档"));
    }
}

void SelectPage::onMarqueeSelected(const QRect &rect) {
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("正在跟踪：这次用的还是开始前的框，等跑完再改框"));
        return;
    }
    // 图上拖框选完了：把矩形填进框选的 4 个数字框（原图像素），
    // 再按它跑跟踪；数字框改了也存，下次打开还在。
    m_boxX1->setValue(rect.left());
    m_boxY1->setValue(rect.top());
    m_boxX2->setValue(rect.right());
    m_boxY2->setValue(rect.bottom());
    saveParams();
    m_statusLabel->setText(tr("已框选 (%1, %2) - (%3, %4)，点“开始跟踪”")
                               .arg(rect.left()).arg(rect.top())
                               .arg(rect.right()).arg(rect.bottom()));
}

void SelectPage::onClearPointsClicked() {
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("正在跟踪，等跑完再清空点和框"));
        return;
    }
    m_fgPoints.clear();
    m_bgPoints.clear();
    m_preview->setPoints(m_fgPoints, m_bgPoints);
    m_pointsList->clear();
    // A-M3：tooltip 写的是“清空已打的点和框”，以前只清点不清框——
    // 现在把四个框 spinbox 也归 0 并存回去。
    m_boxX1->setValue(0);
    m_boxY1->setValue(0);
    m_boxX2->setValue(0);
    m_boxY2->setValue(0);
    savePoints();
    saveParams();
}

void SelectPage::onTrackClicked() {
    if (m_pendingRequest != -1) {
        return;
    }
    // B-M8：模型列表还没读回来（下拉是空的）就点开始，以前发了个空
    // 模型名给桥，桥报 MODEL_UNKNOWN（空名字）。现在先提示，等列表读回来。
    if (m_modelCombo->currentData().toString().isEmpty()) {
        m_statusLabel->setText(tr("模型列表还没读到，等一下再点开始跟踪"));
        return;
    }
    if (m_project->videoPath.isEmpty()) {
        m_statusLabel->setText(tr("先去导入页导入视频"));
        MatteBoxErrorLog::record(QStringLiteral("select"), tr("开始跟踪"),
                                 QStringLiteral("NO_VIDEO"),
                                 tr("先去导入页导入视频，再来跟踪。"));
        return;
    }
    if (m_fgPoints.isEmpty() && m_boxX2->value() <= m_boxX1->value()) {
        m_statusLabel->setText(tr("先在图上点一下人（左键前景），或填一个框"));
        MatteBoxErrorLog::record(QStringLiteral("select"), tr("开始跟踪"),
                                 QStringLiteral("NO_POINTS"),
                                 tr("先在图上点一下人（左键前景），或填一个框，再点开始跟踪。"));
        return;
    }
    // R13-1：打点帧超出范围在这里拦，别发到桥里让 SAM2 炸英文错——
    // 精修页早就这么拦了，粗选页一直漏着。帧号是截取段里的相对帧号。
    const int frame = m_frameSpin->value();
    if (frame < 0 || (m_project->frames > 0 && frame >= m_project->frames)) {
        m_statusLabel->setText(tr("打点帧号超出范围：这段片子共 %1 帧（0 到 %2）")
                                   .arg(m_project->frames)
                                   .arg(m_project->frames - 1));
        MatteBoxErrorLog::record(QStringLiteral("select"), tr("开始跟踪"),
                                 QStringLiteral("FRAME_OUT_OF_RANGE"),
                                 tr("打点帧号 %1 超出范围：这段片子共 %2 帧（0 到 %3）。")
                                     .arg(frame).arg(m_project->frames)
                                     .arg(m_project->frames - 1));
        return;
    }
    saveParams();
    QJsonObject params;
    params[QStringLiteral("window")] = QStringLiteral("粗选");
    params[QStringLiteral("video")] = m_project->videoPath;
    // 帧文件夹是导入页解出来的：以前没发这个字段，runner 一定报
    // “没有帧文件夹”，导入→跟踪全程走不通。
    if (m_project->frameDir.isEmpty()) {
        m_statusLabel->setText(tr("没有帧文件夹：先去导入页重新导入一次视频（导入时会解帧）"));
        MatteBoxErrorLog::record(QStringLiteral("select"), tr("开始跟踪"),
                                 QStringLiteral("NO_FRAME_DIR"),
                                 tr("没有帧文件夹：先去导入页重新导入一次视频（导入时会解帧）。"));
        return;
    }
    params[QStringLiteral("frame_dir")] = m_project->frameDir;
    params[QStringLiteral("frame_idx")] = m_frameSpin->value();
    params[QStringLiteral("obj_id")] = 1;
    // B6：桥要拿原片尺寸把代理 mask 放大回来，没这两个数就没法放大。
    params[QStringLiteral("video_width")] = m_project->width;
    params[QStringLiteral("video_height")] = m_project->height;
    params[QStringLiteral("model")] = m_modelCombo->currentData().toString();
    params[QStringLiteral("threshold")] = m_threshold->value() / 100.0;
    params[QStringLiteral("fill_hole")] = m_fillHole->isChecked();
    params[QStringLiteral("out_dir")] =
        QDir(m_project->outDir).filePath(QStringLiteral("masks"));
    QJsonArray points;
    QJsonArray labels;
    for (const QPoint &p : m_fgPoints) {
        QJsonArray pair;
        pair.append(p.x());
        pair.append(p.y());
        points.append(pair);
        labels.append(1);
    }
    for (const QPoint &p : m_bgPoints) {
        QJsonArray pair;
        pair.append(p.x());
        pair.append(p.y());
        points.append(pair);
        labels.append(0);
    }
    if (!points.isEmpty()) {
        params[QStringLiteral("points")] = points;
        params[QStringLiteral("labels")] = labels;
    }
    if (m_boxX2->value() > m_boxX1->value() && m_boxY2->value() > m_boxY1->value()) {
        QJsonArray box;
        box.append(m_boxX1->value());
        box.append(m_boxY1->value());
        box.append(m_boxX2->value());
        box.append(m_boxY2->value());
        params[QStringLiteral("box")] = box;
    }
    m_pendingAction = QStringLiteral("track");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("sam2Track"), params,
                                             3600000);
    if (m_pendingRequest != -1) {
        setBusy(true);
    }
}

void SelectPage::onResetClicked() {
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("正在跟踪，等跑完再重置"));
        return;
    }
    // B22：以前只重置阈值/填洞/不重叠/方向，模型下拉和框坐标都不动，
    // 却提示“已重置为默认值”，是假话。
    onClearPointsClicked();
    m_frameSpin->setValue(0);
    m_boxX1->setValue(0);
    m_boxY1->setValue(0);
    m_boxX2->setValue(0);
    m_boxY2->setValue(0);
    m_threshold->setValue(0);  // ×100：0 表示 0.0
    m_fillHole->setChecked(true);
    m_nonOverlap->setChecked(true);
    m_directionCombo->setCurrentIndex(0);
    const int idx = m_modelCombo->findData(QStringLiteral("sam2.1_hiera_base_plus"));
    if (idx >= 0) {
        m_modelCombo->setCurrentIndex(idx);
    }
    saveParams();
    m_statusLabel->setText(tr("已重置为默认值"));
}

void SelectPage::setBusy(bool busy) {
    // 开始跟踪在时间轴行最右（绿色主按钮），跑起来禁用它；停止是它
    // 旁边的“取消”，走 MatteTaskBar 的停止协议。
    m_timeline->setPrimaryEnabled(!busy);
    m_timeline->setPrimaryState(busy ? PageShared::TimelineBar::PrimaryRunning
                                     : PageShared::TimelineBar::PrimaryIdle);
    m_statusLabel->setText(busy ? tr("正在跟踪全片…") : tr("就绪"));
}

void SelectPage::onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload) {
    if (id == m_modelsRequest) {
        m_modelsRequest = -1;
        if (!ok) {
            MatteBoxErrorLog::recordError(QStringLiteral("select"),
                                         tr("读模型列表"), payload);
        }
        if (ok) {
            const QJsonArray models = payload.value(QStringLiteral("models")).toArray();
            const QString saved = PageShared::settingsValue("mattebox/sam/model",
                                                "sam2.1_hiera_base_plus").toString();
            // 公用模型下拉：只列已下载的；一个都没装时显示提示行，
            // “开始跟踪”也禁用（时间轴主按钮）。
            const int installedCount = PageShared::applyInstalledModels(
                m_modelCombo, models, QStringLiteral("sam2"), saved, m_modelHint);
            if (m_pendingRequest == -1) {
                m_timeline->setPrimaryEnabled(installedCount > 0);
                m_timeline->setPrimaryStartToolTip(
                    installedCount > 0
                        ? tr("用已打的点/框跑全片跟踪，出硬 mask。")
                        : tr("还不能开始：没装粗选模型。先点上方“打开模型管理”下载 SAM2.1。"));
            }
        }
        return;
    }
    if (id != m_pendingRequest) {
        return;
    }
    m_pendingRequest = -1;
    setBusy(false);
    if (!ok) {
        if (payload.value(QStringLiteral("code")).toString() ==
            QStringLiteral("TASK_STOPPED")) {
            // 用户点的停止：不算失败，半成品信息在桥回的消息里。
            m_statusLabel->setText(tr("已停止：跟踪没跑完，半成品不完整"));
            return;
        }
        MatteBoxErrorLog::recordError(QStringLiteral("select"),
                                      tr("开始跟踪"), payload);
        // 以前只写“跟踪失败”，桥给的原因全吞了，用户不知道缺什么。
        m_statusLabel->setText(tr("跟踪失败：%1").arg(PageShared::bridgeErrorText(payload)));
        return;
    }
    const QJsonArray masks = payload.value(QStringLiteral("masks")).toArray();
    if (!masks.isEmpty()) {
        m_project->maskPath = masks.first().toString();
        // 注意：frameDir 是导入页解出的帧文件夹，不要改成 mask 目录。
    }
    m_statusLabel->setText(tr("跟踪完成：%1 帧，第一帧 mask 已交给抠像页")
                               .arg(payload.value(QStringLiteral("frames")).toInt()));
}
