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
#include "../windows/mattebox_shortcuts.h"
#include <QDir>
#include <QHBoxLayout>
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
    m_preview->setClickable(true);  // 左键前景点（绿），右键背景点（红）
    m_preview->setToolTip(tr("左键前景点（绿），右键背景点（红）。跟丢了在丢的那帧补点。"));
    m_modelCombo = new OptionSelect(this);
    m_modelCombo->setToolTip(tr("模型：SAM2 各档。默认 base_plus（平衡，5060 Ti 推荐）。"));
    m_pointsList = new QListWidget(this);
    m_pointsList->setToolTip(tr("已打的点：绿=前景，红=背景。"));
    m_pointX = new NumberInput(this);
    m_pointX->setRange(0, 100000);
    m_pointY = new NumberInput(this);
    m_pointY->setRange(0, 100000);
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

    // 竖工具栏（参考图：紧贴查看器右侧）：点选 / 框选 / 手形 / 放大镜
    // 是切换类工具（画布模式跟着切），加前景点 / 删选中点 / 开始跟踪 /
    // 重置是一次性动作。画笔不在这里：桥的 sam2Track 只接点/框，
    // 画笔修 mask 是精修页的功能，粗选页先打点。
    m_preview->setTools({
        {QStringLiteral("point"), QStringLiteral("point"),
         tr("点选"), tr("左键前景点（绿），右键背景点（红）。"),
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
        {QStringLiteral("add-point"), QStringLiteral("plus"),
         tr("加前景点"), tr("按下面“点坐标”加一个前景点。"),
         QString(), true, false},
        {QStringLiteral("delete-point"), QStringLiteral("trash"),
         tr("删选中点"), tr("删掉点列表里选中的那一个点（只删一个，不清空）。"),
         QString(), true, false},
        {QStringLiteral("track"), QStringLiteral("play"),
         tr("开始跟踪"), tr("用已打的点/框跑全片跟踪，出硬 mask。"),
         QStringLiteral("Ctrl+R"), true, false},
        {QStringLiteral("reset"), QStringLiteral("refresh"),
         tr("重置"), tr("清空已打的点和框，恢复默认参数。"),
         QString(), true, false},
    });
    connect(m_preview, &PageShared::CompareViewer::toolActivated, this,
            [this](const QString &id) {
                if (id == QStringLiteral("add-point")) {
                    onAddPointClicked();
                } else if (id == QStringLiteral("delete-point")) {
                    onDeletePointClicked();
                } else if (id == QStringLiteral("track")) {
                    onTrackClicked();
                } else if (id == QStringLiteral("reset")) {
                    onResetClicked();
                }
            });
    connect(m_preview, &PageShared::CompareViewer::currentToolChanged, this,
            &SelectPage::onToolChanged);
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
    // 点坐标、框选都拆行：原来一行塞 2 个数字框 + 2 个按钮 / 4 个数字框，
    // 280 像素卡片根本放不下，截图里后面的框被窗口边裁掉。现在一行
    // 一格，用公用的 labeledRow（标签 + 数字框），不手写 QHBoxLayout。
    pointCard->addLayout(PageShared::labeledRow(tr("点坐标 X"), m_pointX,
                                 tr("点坐标 X：按这个坐标加前景点。")));
    pointCard->addLayout(PageShared::labeledRow(tr("点坐标 Y"), m_pointY,
                                 tr("点坐标 Y：按这个坐标加前景点。")));
    auto *pointBtnRow = new QHBoxLayout();
    auto *addPointButton = PageShared::makeButton(nullptr, tr("加前景点"),
                                      tr("按上面坐标加一个前景点。"), true, this);
    pointBtnRow->addWidget(addPointButton);
    auto *deletePointButton = PageShared::makeButton(nullptr, tr("删选中点"),
                                      tr("删掉点列表里选中的那一个点（只删一个，不清空）。"), true, this);
    pointBtnRow->addWidget(deletePointButton);
    auto *clearButton = PageShared::makeButton(nullptr, tr("清空点"),
                                   tr("清空已打的点和框。"), true, this);
    pointBtnRow->addWidget(clearButton);
    pointBtnRow->addStretch();
    pointCard->addLayout(pointBtnRow);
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
    connect(addPointButton, &ActionButton::clicked, this,
            &SelectPage::onAddPointClicked);
    connect(deletePointButton, &ActionButton::clicked, this,
            &SelectPage::onDeletePointClicked);
    connect(clearButton, &ActionButton::clicked, this,
            &SelectPage::onClearPointsClicked);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &SelectPage::onBridgeRequestFinished);
    connect(m_preview, &PageShared::CompareViewer::viewChanged, this,
            &SelectPage::onViewChanged);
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
    connect(m_pointX, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SelectPage::saveParams);
    connect(m_pointY, QOverload<int>::of(&QSpinBox::valueChanged),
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
    // B22：点坐标输入框以前从不保存，切页回来就丢了。
    m_pointX->setValue(PageShared::settingsValue("mattebox/sam/point_x", 0).toInt());
    m_pointY->setValue(PageShared::settingsValue("mattebox/sam/point_y", 0).toInt());
    m_boxX1->setValue(PageShared::settingsValue("mattebox/sam/box_x1", 0).toInt());
    m_boxY1->setValue(PageShared::settingsValue("mattebox/sam/box_y1", 0).toInt());
    m_boxX2->setValue(PageShared::settingsValue("mattebox/sam/box_x2", 0).toInt());
    m_boxY2->setValue(PageShared::settingsValue("mattebox/sam/box_y2", 0).toInt());
}

void SelectPage::saveParams() {
    PageShared::setSettingsValue("mattebox/sam/frame_idx", m_frameSpin->value());
    PageShared::setSettingsValue("mattebox/sam/point_x", m_pointX->value());
    PageShared::setSettingsValue("mattebox/sam/point_y", m_pointY->value());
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
        m_pointsList->addItem(QStringLiteral("前景 (%1, %2)").arg(p.x()).arg(p.y()));
    }
    for (const QPoint &p : m_bgPoints) {
        m_pointsList->addItem(QStringLiteral("背景 (%1, %2)").arg(p.x()).arg(p.y()));
    }
    m_preview->setPoints(m_fgPoints, m_bgPoints);
}

void SelectPage::refreshModels() {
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
    if (foreground) {
        m_fgPoints.append(pos);
    } else {
        m_bgPoints.append(pos);
    }
    m_preview->setPoints(m_fgPoints, m_bgPoints);
    m_pointsList->addItem(QStringLiteral("%1 (%2, %3)")
                              .arg(foreground ? tr("前景") : tr("背景"))
                              .arg(pos.x())
                              .arg(pos.y()));
    savePoints();  // 切页会销毁本页，打了点就存
}

void SelectPage::onAddPointClicked() {
    onPointClicked(QPoint(m_pointX->value(), m_pointY->value()), true);
}

void SelectPage::onDeletePointClicked() {
    // 删选中点：只删列表里选中的那一个。点列表前面是前景点、后面是
    // 背景点，按行号分到两串里；没选中时状态栏明说，不静默。
    const int row = m_pointsList->currentRow();
    if (row < 0) {
        m_statusLabel->setText(tr("先在点列表里选中一个点再删"));
        return;
    }
    if (row < m_fgPoints.size()) {
        m_fgPoints.removeAt(row);
    } else {
        m_bgPoints.removeAt(row - m_fgPoints.size());
    }
    delete m_pointsList->takeItem(row);
    m_preview->setPoints(m_fgPoints, m_bgPoints);
    savePoints();
}

void SelectPage::onExportLogClicked() {
    PageShared::exportLogFor(QStringLiteral("select"), this, m_statusLabel);
}

void SelectPage::onToolChanged(const QString &id) {
    // 竖工具栏切模式：点选 = 原来的打点，框选 = 图上拖框，
    // 手形 = 平移，放大镜 = 点一下放大一档。
    if (id == QStringLiteral("point")) {
        m_preview->setToolMode(PageShared::CompareViewer::ToolSelect);
    } else if (id == QStringLiteral("marquee")) {
        m_preview->setToolMode(PageShared::CompareViewer::ToolMarquee);
    } else if (id == QStringLiteral("hand")) {
        m_preview->setToolMode(PageShared::CompareViewer::ToolHand);
    } else if (id == QStringLiteral("zoom")) {
        m_preview->setToolMode(PageShared::CompareViewer::ToolZoom);
    }
}

void SelectPage::onMarqueeSelected(const QRect &rect) {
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
    // B22：以前只重置阈值/填洞/不重叠/方向，模型下拉和框坐标都不动，
    // 却提示“已重置为默认值”，是假话。
    onClearPointsClicked();
    m_frameSpin->setValue(0);
    m_pointX->setValue(0);
    m_pointY->setValue(0);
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
    if (id != m_pendingRequest) {
        return;
    }
    m_pendingRequest = -1;
    setBusy(false);
    if (m_pendingAction == QStringLiteral("loadModels")) {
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
            m_timeline->setPrimaryEnabled(installedCount > 0);
        }
        return;
    }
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
