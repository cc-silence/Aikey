// 时间轴实现（刻度尺 + 时间轴条）。见 mattebox_timeline_bar.h。

#include "mattebox_timeline_bar.h"

#include "../controls/action_button.h"
#include "../controls/number_input.h"
#include "../theme/pixel_paint.h"
#include "../theme/theme.h"
#include "../windows/mattebox_shortcuts.h"
#include <QAbstractSpinBox>
#include <QApplication>
#include <QEvent>
#include <QLineEdit>
#include <QShortcut>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

namespace PageShared {

// ---- TimelineBar：Fusion 风格时间轴（第 3 轮重做）。
// 上行：刻度尺（帧号 + 播放头 + 入/出范围，点一下定位，拖入/出点改范围）；
// 下行左：入点 / 出点数字框 + 帧号 / 帧率 / 时间码；
// 下行右：运输按钮（只有一套：跳到范围开头 / 上一帧 / 播放 / 下一帧 /
// 跳到范围结尾 / 循环），再往右是绿色主按钮（开始抠像 / 暂停 / 继续 /
// 取消）。缩略图条已删（CC：缩略图没用，这是抠像不是剪辑）。
// 刻度尺是 .cpp 里的局部类，不走 moc：不用信号，用回调，
// TimelineBar 在构造时把回调接上。
class TimelineRuler final : public QWidget {
public:
    explicit TimelineRuler(QWidget *parent = nullptr) : QWidget(parent) {
        setMinimumHeight(30);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMouseTracking(true);
    }
    void setValues(int total, int frame, int inFrame, int outFrame) {
        m_total = qMax(0, total);
        m_frame = frame;
        m_in = inFrame;
        m_out = outFrame;
        update();
    }
    std::function<void(int)> onSeek;
    std::function<void(int, int)> onRange;

protected:
    void paintEvent(QPaintEvent *) override {
        if (m_total <= 0) {
            // 没导入视频：标尺留位不画（不画底、不画“没有帧”），
            // widget 还在布局里占 30px 高，界面不上下跳；导入视频
            // 后 m_total > 0，帧号刻度照常画出来（CC 2026-12-11）。
            return;
        }
        QPainter painter(this);
        // 标尺底色跟主题走：深色保持现在的 (26,26,30)，浅色用模板 surface 色。
        painter.fillRect(rect(), Theme::dark ? QColor(26, 26, 30) : Theme::surface);
        const int w = width();
        const int h = height();
        auto frameToX = [this, w](int frame) {
            if (m_total <= 1) {
                return 0;
            }
            return qRound(frame * (w - 1.0) / (m_total - 1));
        };
        // 范围底色：入/出点之间浅蓝，之外暗灰。浅色主题下蓝要
        // 更实一点，不然白底上几乎看不出范围（审计实测）。
        const int inX = frameToX(qBound(0, m_in, m_total - 1));
        const int outX = frameToX(qBound(0, m_out, m_total - 1));
        painter.fillRect(QRect(inX, 0, outX - inX + 1, h),
                         QColor(47, 125, 225, Theme::dark ? 60 : 95));
        // 刻度：帧号每隔一段标一个，间距按宽度自适应（约 70 像素一个号）。
        int step = 1;
        for (const int cand : {1, 5, 10, 25, 50, 100, 250, 500, 1000,
                               2500, 5000, 10000, 25000}) {
            if (m_total / cand * 70 <= w || cand == 25000) {
                step = cand;
                break;
            }
        }
        // 浅色主题刻度/帧号用正文色不用次要色：次要灰在白底+
        // 浅蓝范围上近乎不可见（审计实测），对比度要跟主题走。
        const QColor tickColor = Theme::dark ? QColor(150, 150, 150)
                                             : Theme::text;
        painter.setPen(tickColor);
        QFont font = painter.font();
        font.setPixelSize(11);
        painter.setFont(font);
        for (int f = 0; f < m_total; f += step) {
            const int x = frameToX(f);
            // 标尺刻度、入/出点线、播放头都走 PixelPaint::line：
            // 页面不准自己写 QPen/drawLine。
            PixelPaint::line(painter, QPointF(x, h - 8), QPointF(x, h),
                             tickColor, 1);
            painter.drawText(QRect(x + 3, 2, 60, 14), Qt::AlignLeft | Qt::AlignTop,
                             QString::number(f));
        }
        // 入/出点手柄：两条竖线 + 小三角。
        PixelPaint::line(painter, QPointF(inX, 0), QPointF(inX, h),
                         QColor(47, 125, 225), 2);
        PixelPaint::line(painter, QPointF(outX, 0), QPointF(outX, h),
                         QColor(47, 125, 225), 2);
        // 播放头：蓝色竖线 + 顶部帧号。
        const int px = frameToX(qBound(0, m_frame, m_total - 1));
        PixelPaint::line(painter, QPointF(px, 0), QPointF(px, h),
                         QColor(80, 160, 255), 2);
        // 播放头帧号：深色底白字，浅色底深色字（白字在浅底上看不见）。
        painter.setPen(Theme::dark ? Qt::white : Theme::text);
        painter.drawText(QRect(qBound(0, px - 24, w - 48), 2, 48, 14),
                         Qt::AlignCenter, QString::number(m_frame));
        // 底边分隔线：浅色下把标尺和下面一行分开，不然白底连成一片。
        PixelPaint::line(painter, QPointF(0, h - 1), QPointF(w, h - 1),
                         Theme::divider, 1);
    }
    void mousePressEvent(QMouseEvent *event) override {
        if (m_total <= 1 || event->button() != Qt::LeftButton) {
            return;
        }
        const int w = width();
        auto xToFrame = [this, w](int x) {
            return qBound(0, qRound(x * (m_total - 1.0) / qMax(1, w - 1)),
                          m_total - 1);
        };
        auto frameToX = [this, w](int frame) {
            return qRound(frame * (w - 1.0) / (m_total - 1));
        };
        const int x = event->pos().x();
        if (m_in == m_out && qAbs(x - frameToX(m_in)) <= 6) {
            m_drag = 4;  // 入=出重叠：往哪边拖就动哪边的手柄
        } else if (qAbs(x - frameToX(m_in)) <= 6) {
            m_drag = 1;  // 拖入点
        } else if (qAbs(x - frameToX(m_out)) <= 6) {
            m_drag = 2;  // 拖出点
        } else {
            m_drag = 3;  // 点播：定位播放头，按住拖继续定位
            if (onSeek) {
                onSeek(xToFrame(x));
            }
        }
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        if (m_total <= 1 || m_drag == 0) {
            return;
        }
        const int w = width();
        const int frame = qBound(
            0, qRound(event->pos().x() * (m_total - 1.0) / qMax(1, w - 1)),
            m_total - 1);
        if (m_drag == 4) {
            // 单帧范围展开：拖右动出点、拖左动入点，不然入点
            // 被出点钳住、范围永远扩不开。
            if (frame > m_out) {
                m_drag = 2;
                m_out = frame;
            } else if (frame < m_in) {
                m_drag = 1;
                m_in = frame;
            } else {
                return;
            }
            if (onRange) {
                onRange(m_in, m_out);
            }
        } else if (m_drag == 1) {
            m_in = qMin(frame, m_out);
            if (onRange) {
                onRange(m_in, m_out);
            }
        } else if (m_drag == 2) {
            m_out = qMax(frame, m_in);
            if (onRange) {
                onRange(m_in, m_out);
            }
        } else if (m_drag == 3) {
            if (onSeek) {
                onSeek(frame);
            }
        }
        update();
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton) {
            m_drag = 0;
        }
    }

private:
    int m_total = 0;
    int m_frame = 0;
    int m_in = 0;
    int m_out = 0;
    int m_drag = 0;  // 0 没拖，1 入点，2 出点，3 点播，4 入=出待定
};

TimelineBar::TimelineBar(QWidget *parent) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    // 上行：刻度尺。
    auto *ruler = new TimelineRuler(this);
    m_ruler = ruler;
    ruler->onSeek = [this](int frame) { onRulerSeek(frame); };
    ruler->onRange = [this](int inFrame, int outFrame) {
        onRulerRangeChanged(inFrame, outFrame);
    };
    layout->addWidget(ruler);
    // 下行：左只有入点 / 出点（第 4 轮：帧号 / 帧率 / 时间码 / 蓝色帧号
    // pill 全删了，CC 说“都不要了”），右 = 运输 + 主按钮。
    // 入/出点是模板 NumberInput（没有上下小箭头，键盘上下键 / 打字改值）。
    auto *row = new QHBoxLayout();
    row->setSpacing(10);
    auto *inLabel = new QLabel(tr("入点"), this);
    row->addWidget(inLabel);
    m_inSpin = new NumberInput(this);
    // 打字时别实时提交：入点=10 时出点打 20，中间值 2 会被钳回 10 并
    // 重写文本，后面的数字全被吃掉。关掉 keyboardTracking 后打字在
    // 回车/失焦才提交，上下箭头步进仍然即时。
    m_inSpin->setKeyboardTracking(false);
    m_inSpin->setRange(0, 0);
    // 第 4 轮：给入点/出点定个最小宽。NumberInput 里的 TextInput
    // 文字有左右内边距，框太窄时 3 位帧号（比如 299）会被截成
    // “2…”，0 帧时甚至只剩半个“0”。72dp 放 4 位数也够。
    // 用 Theme::dp 而不是写死像素：Windows 上 125%/150% 缩放时
    // 跟着模板的界面缩放走，框不会被系统缩放压扁。
    m_inSpin->setMinimumWidth(Theme::dp(72));
    m_inSpin->setToolTip(tr("渲染范围起点（入点）：播放、抠像都从这里开始。"
                            "点一下全选，直接打数字，回车/点别处才生效。"));
    m_inSpin->installEventFilter(this);
    if (m_inSpin->focusProxy())
        m_inSpin->focusProxy()->installEventFilter(this);
    connect(m_inSpin, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int value) {
                if (value != m_in) {
                    const int before = m_frame;
                    setRange(value, m_out);
                    if (m_frame != before) {
                        emit frameChanged(m_frame);
                    }
                    emit rangeChanged(m_in, m_out);
                }
            });
    row->addWidget(m_inSpin);
    auto *outLabel = new QLabel(tr("出点"), this);
    row->addWidget(outLabel);
    m_outSpin = new NumberInput(this);
    m_outSpin->setKeyboardTracking(false);  // 同入点：打字别被钳制吃数字
    m_outSpin->setRange(0, 0);
    m_outSpin->setMinimumWidth(Theme::dp(72));  // 同入点：第 4 轮防 299 被截断。
    m_outSpin->setToolTip(tr("渲染范围终点（出点）：播放、抠像到这里停。"
                             "点一下全选，直接打数字，回车/点别处才生效。"));
    m_outSpin->installEventFilter(this);
    if (m_outSpin->focusProxy())
        m_outSpin->focusProxy()->installEventFilter(this);
    connect(m_outSpin, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int value) {
                if (value != m_out) {
                    const int before = m_frame;
                    setRange(m_in, value);
                    if (m_frame != before) {
                        emit frameChanged(m_frame);
                    }
                    emit rangeChanged(m_in, m_out);
                }
            });
    row->addWidget(m_outSpin);
    // 当前帧数字读数：标尺顶上播放头帧号太小/会被刻度号盖，
    // 下行空间够，放一个“第 X / 共 Y 帧”一眼看清停在哪帧。
    m_frameLabel = new QLabel(this);
    m_frameLabel->setToolTip(tr("当前帧 / 总帧数"));
    row->addWidget(m_frameLabel);
    row->addStretch();
    // 运输按钮（只有一套，不重复）：跳到范围开头 / 上一帧 / 播放 /
    // 下一帧 / 跳到范围结尾 / 循环。第 4 轮：全是模板 ActionButton，
    // 不用手写 QSS 的 QToolButton。播放按钮是 Primary（蓝底），
    // 不然它和“下一帧”都是一个 ▶，分不清哪个是播放。
    auto makeAction = [this](const QString &text, const QString &tooltip,
                             QAction **actionOut = nullptr) {
        auto *action = new QAction(text, this);
        action->setToolTip(tooltip);
        if (actionOut) {
            *actionOut = action;
        }
        return action;
    };
    auto *toStart = makeTransportButton(makeAction(tr("|◀"), tr("跳到范围开头（Ctrl+[ 也是）")));
    connect(toStart, &ActionButton::clicked, this, &TimelineBar::onJumpToStart);
    row->addWidget(toStart);
    auto *prevButton = makeTransportButton(makeAction(tr("◀"), tr("上一帧（[ 或 ←）")));
    connect(prevButton, &ActionButton::clicked, this, [this] { onStepFrame(-1); });
    row->addWidget(prevButton);
    m_playButton = makeTransportButton(
        makeAction(tr("▶"), tr("播放 / 暂停（空格）"), &m_playAction),
        ActionButton::Appearance::Primary);
    connect(m_playButton, &ActionButton::clicked, this, &TimelineBar::onPlayToggled);
    row->addWidget(m_playButton);
    auto *nextButton = makeTransportButton(makeAction(tr("▶"), tr("下一帧（] 或 →）")));
    connect(nextButton, &ActionButton::clicked, this, [this] { onStepFrame(1); });
    row->addWidget(nextButton);
    auto *toEnd = makeTransportButton(makeAction(tr("▶|"), tr("跳到范围结尾（Ctrl+] 也是）")));
    connect(toEnd, &ActionButton::clicked, this, &TimelineBar::onJumpToEnd);
    row->addWidget(toEnd);
    m_loopButton = makeTransportButton(
        makeAction(tr("↻"), tr("循环：在入/出点之间循环播放"), &m_loopAction));
    m_loopAction->setCheckable(true);
    connect(m_loopAction, &QAction::toggled, this, &TimelineBar::onLoopToggled);
    row->addWidget(m_loopButton);
    // 最右：主按钮（第 3 轮：从查看器顶栏搬到这里，时间轴行最右）。
    // 没开始是绿色“▶ 开始抠像”；跑起来变成“❚❚ 暂停”+“✕ 取消”；
    // 暂停后“▶ 继续”+“✕ 取消”。默认全藏着——只有抠像页开它。
    // 第 4 轮：全是模板 ActionButton，颜色走模板 Appearance：
    // 开始 / 继续是 Success（绿，CC 定好的主按钮色），暂停是
    // Primary（蓝，第 3 轮的琥珀黄模板里没有），取消是 Danger（红）。
    auto primaryButton = [this, &row](const QString &text, const QString &tooltip,
                                      ActionButton::Appearance appearance,
                                      QAction **actionOut = nullptr) {
        auto *action = new QAction(text, this);
        action->setToolTip(tooltip);
        if (actionOut) {
            *actionOut = action;
        }
        auto *button = new ActionButton(action, QString(), 0, this, appearance);
        button->setVisible(false);
        row->addWidget(button);
        return button;
    };
    m_primaryStart = primaryButton(tr("▶ 开始抠像"),
        tr("开始抠像：用第一帧 mask 跑 MatAnyone 2，全片出软 alpha。"),
        ActionButton::Appearance::Success, &m_primaryStartAction);
    connect(m_primaryStart, &ActionButton::clicked, this,
            [this] { emit primaryStartClicked(); });
    m_primaryPause = primaryButton(tr("❚❚ 暂停"),
        tr("暂停抠像：runner 先停住不动，点“继续”接着跑，不用重头来。"),
        ActionButton::Appearance::Primary, &m_primaryPauseAction);
    connect(m_primaryPause, &ActionButton::clicked, this,
            [this] { emit primaryPauseClicked(); });
    m_primaryResume = primaryButton(tr("▶ 继续"),
        tr("继续抠像：从暂停的地方接着跑。"),
        ActionButton::Appearance::Success, &m_primaryResumeAction);
    connect(m_primaryResume, &ActionButton::clicked, this,
            [this] { emit primaryResumeClicked(); });
    m_primaryCancel = primaryButton(tr("✕ 取消"),
        tr("取消抠像：停掉当前任务，导航解开，能切页。之前写出的文件不完整，别当正式结果用。"),
        ActionButton::Appearance::Danger, &m_primaryCancelAction);
    connect(m_primaryCancel, &ActionButton::clicked, this,
            [this] { emit primaryCancelClicked(); });
    layout->addLayout(row);

    // 播放/逐帧快捷键在这里统一注册：每页都有时间轴，以前只有抠像页
    // 注册，别的页按空格/[ ] 没反应，tooltip 和快捷键表却写着已接通。
    {
        auto addShortcut = [this](const QString &id, bool alt, auto slot) {
            const QKeySequence seq = MatteboxShortcuts::sequence(id, alt);
            if (seq.isEmpty()) {
                return;
            }
            auto *sc = new QShortcut(seq, this);
            connect(sc, &QShortcut::activated, this, [slot] {
                // 正在参数框里打字时，空格/字母是输入不是播放快捷键。
                QWidget *focus = QApplication::focusWidget();
                if (qobject_cast<QLineEdit *>(focus)
                    || qobject_cast<QAbstractSpinBox *>(focus))
                    return;
                slot();
            });
        };
        addShortcut(QStringLiteral("play_pause"), false, [this] { playPause(); });
        addShortcut(QStringLiteral("reverse"), false, [this] { playReverse(); });
        addShortcut(QStringLiteral("stop_play"), false, [this] { stopPlayback(); });
        addShortcut(QStringLiteral("forward"), false, [this] { playForward(); });
        addShortcut(QStringLiteral("prev_frame"), false, [this] { stepFrame(-1); });
        addShortcut(QStringLiteral("prev_frame"), true, [this] { stepFrame(-1); });
        addShortcut(QStringLiteral("next_frame"), false, [this] { stepFrame(1); });
        addShortcut(QStringLiteral("next_frame"), true, [this] { stepFrame(1); });
        addShortcut(QStringLiteral("jump10_back"), false, [this] { jumpFrames(-10); });
        addShortcut(QStringLiteral("jump10_fwd"), false, [this] { jumpFrames(10); });
        addShortcut(QStringLiteral("range_start"), false, [this] { jumpToRangeStart(); });
        addShortcut(QStringLiteral("range_end"), false, [this] { jumpToRangeEnd(); });
    }
    m_timer = new QTimer(this);
    connect(m_timer, &QTimer::timeout, this, &TimelineBar::onTick);
    updateLabels();
    updatePlayButtons();
    updatePrimaryButtons();
}

ActionButton *TimelineBar::makeTransportButton(
    QAction *action, ActionButton::Appearance appearance) {
    // 第 4 轮：运输按钮是模板 ActionButton（Plain：平时透明底，
    // 悬停才有底色；播放那颗单独传 Primary 蓝底）。勾选态（循环）
    // 走 QAction::setCheckable，模板自己画选中态。
    return new ActionButton(action, QString(), 0, this, appearance);
}

bool TimelineBar::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::FocusIn) {
        // 获焦全选（延迟一拍，等点击定位光标的默认处理跑完再选，
        // 不然鼠标点下去又把选区冲掉）。
        for (NumberInput *spin : {m_inSpin, m_outSpin}) {
            if (spin && (watched == spin || watched == spin->focusProxy())) {
                QTimer::singleShot(0, spin, [spin] { spin->selectAll(); });
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void TimelineBar::updateLabels() {
    if (auto *ruler = static_cast<TimelineRuler *>(m_ruler)) {
        ruler->setValues(m_total, m_frame, m_in, m_out);
    }
    if (m_frameLabel) {
        m_frameLabel->setText(
            m_total > 0
                ? tr("第 %1 / 共 %2 帧").arg(m_frame).arg(m_total)
                : tr("还没有帧"));
    }
    if (m_inSpin) {
        const QSignalBlocker blockIn(m_inSpin);
        const QSignalBlocker blockOut(m_outSpin);
        m_inSpin->setRange(0, qMax(0, m_total - 1));
        m_outSpin->setRange(0, qMax(0, m_total - 1));
        // 正在打字的框不回写：播放/切帧每帧都走 updateLabels，
        // setValue 会把打了一半的多位数冲掉、光标跳走，看着像
        // “逐字提交被钳”（审计实测；keyboardTracking 已关，
        // 提交本身是回车/失焦才发生的，冲字的是这里）。
        // 失焦/回车提交后 valueChanged 会再走 setRange 同步。
        if (!m_inSpin->hasFocus()
            && !(m_inSpin->focusProxy() && m_inSpin->focusProxy()->hasFocus()))
            m_inSpin->setValue(m_in);
        if (!m_outSpin->hasFocus()
            && !(m_outSpin->focusProxy()
                 && m_outSpin->focusProxy()->hasFocus()))
            m_outSpin->setValue(m_out);
    }
}

void TimelineBar::updatePlayButtons() {
    const QString text = m_playing ? tr("❚❚") : tr("▶");
    if (m_playAction) {
        m_playAction->setText(text);
    }
}

void TimelineBar::updatePrimaryButtons() {
    const bool show = m_primaryState != PrimaryHidden;
    if (m_primaryStart) {
        m_primaryStart->setVisible(show && m_primaryState == PrimaryIdle);
    }
    if (m_primaryPause) {
        m_primaryPause->setVisible(show && m_primaryPauseEnabled && m_primaryState == PrimaryRunning);
    }
    if (m_primaryResume) {
        m_primaryResume->setVisible(show && m_primaryPauseEnabled && m_primaryState == PrimaryPaused);
    }
    if (m_primaryCancel) {
        m_primaryCancel->setVisible(show && (m_primaryState == PrimaryRunning ||
                                             m_primaryState == PrimaryPaused));
    }
}

void TimelineBar::setPrimaryState(PrimaryState state) {
    m_primaryState = state;
    updatePrimaryButtons();
}

void TimelineBar::setPrimaryLabels(const QString &start, const QString &startTooltip,
                                   const QString &pause, const QString &pauseTooltip,
                                   const QString &resume, const QString &resumeTooltip,
                                   const QString &cancel, const QString &cancelTooltip) {
    // 文案走 QAction::setText / setToolTip（ActionButton 是 QAction 驱动的）。
    // 空串 = 不改这一项。
    auto apply = [](QAction *action, const QString &text, const QString &tip) {
        if (!action) {
            return;
        }
        if (!text.isEmpty()) {
            action->setText(text);
        }
        if (!tip.isEmpty()) {
            action->setToolTip(tip);
        }
    };
    // 暂停标签传空串 = 这页没有暂停（导入页只有取消），按钮藏起来，
    // 别显示默认的“暂停抠像”文案骗人。
    m_primaryPauseEnabled = !pause.isEmpty();
    apply(m_primaryStartAction, start, startTooltip);
    apply(m_primaryPauseAction, pause, pauseTooltip);
    apply(m_primaryResumeAction, resume, resumeTooltip);
    apply(m_primaryCancelAction, cancel, cancelTooltip);
    updatePrimaryButtons();
}

void TimelineBar::setPrimaryEnabled(bool enabled) {
    // 开始按钮的启用/禁用改 QAction（ActionButton 是 QAction 驱动的）。
    // 没装模型时禁用，按钮是模板的禁用灰；装了模型就亮绿（Success）。
    if (m_primaryStartAction) {
        m_primaryStartAction->setEnabled(enabled);
    }
}

void TimelineBar::setPrimaryStartToolTip(const QString &tip) {
    if (m_primaryStartAction) {
        m_primaryStartAction->setToolTip(tip);
    }
    if (m_primaryStart) {
        m_primaryStart->setToolTip(tip);
    }
}

bool TimelineBar::loop() const {
    return m_loopAction && m_loopAction->isChecked();
}

void TimelineBar::setLoop(bool on) {
    if (m_loopAction) {
        m_loopAction->setChecked(on);
    }
}

void TimelineBar::setRange(int inFrame, int outFrame) {
    m_hasRange = true;
    if (m_total <= 0) {
        // 还没帧也记住范围（打开工程时先定范围、帧数后到），
        // setFrames 时再钳到总帧数内，不丢。
        m_in = qMax(0, inFrame);
        m_out = qMax(m_in, outFrame);
        updateLabels();
        return;
    }
    m_in = qBound(0, inFrame, m_total - 1);
    m_out = qBound(m_in, outFrame, m_total - 1);
    // 播放头在范围外就拉回入点。frameChanged 由用户操作入口
    // （标尺拖范围/入出点框）补发，这里不发：打开工程时也调
    // setRange，那时工作区选中还是旧工程的，发了会把帧号
    // 写进新工程的节点参数。
    if (m_frame < m_in || m_frame > m_out) {
        m_frame = m_in;
    }
    updateLabels();
}

void TimelineBar::resetRange() {
    m_hasRange = false;
    m_in = 0;
    m_out = qMax(0, m_total - 1);
    updateLabels();
}

void TimelineBar::setFrames(int totalFrames, const QString &frameDir, double fps) {
    Q_UNUSED(frameDir)  // 第 3 轮：缩略图条删了，帧文件夹不再用来取缩略图
    m_total = qMax(0, totalFrames);
    m_fps = qBound(0.1, fps > 0 ? fps : 25.0, 240.0);
    // 范围是工程的渲染范围，不随切节点/刷新重置：以前这里
    // 无条件复位整段，用户定好的入/出点一切节点就没了，
    // 保存时还静默变回整段。定过范围只钳到新总帧数内；
    // 没定过才默认整段。总帧变 0 时保留范围数值等帧回来。
    if (!m_hasRange) {
        m_in = 0;
        m_out = qMax(0, m_total - 1);
    } else if (m_total > 0) {
        m_in = qBound(0, m_in, m_total - 1);
        m_out = qBound(m_in, m_out, m_total - 1);
    }
    if (m_total <= 1 && m_playing) {
        setPlaying(false, m_direction);
    }
    setFrame(qMin(m_frame, qMax(0, m_total - 1)));
    updateLabels();
}

void TimelineBar::setFrame(int frame) {
    m_frame = qBound(0, frame, qMax(0, m_total - 1));
    updateLabels();
}

void TimelineBar::setPlaying(bool playing, int direction) {
    if (playing && m_total <= 1) {
        return;  // 没帧可播，别假装在播（停播永远允许）
    }
    m_playing = playing;
    m_direction = direction >= 0 ? 1 : -1;
    updatePlayButtons();
    if (m_playing) {
        // 播放头在范围外（逐帧步出去的）先拉回范围端再播。
        if (m_direction > 0 && (m_frame >= m_out || m_frame < m_in)) {
            setFrame(m_in);
            emit frameChanged(m_frame);
        } else if (m_direction < 0
                   && (m_frame <= m_in || m_frame > m_out)) {
            setFrame(m_out);
            emit frameChanged(m_frame);
        }
        m_timer->start(qMax(16, static_cast<int>(1000.0 / m_fps)));
    } else {
        m_timer->stop();
    }
}

void TimelineBar::onPlayToggled() {
    if (m_playing) {
        setPlaying(false, m_direction);
    } else {
        setPlaying(true, 1);
    }
}

void TimelineBar::playPause() { onPlayToggled(); }
void TimelineBar::playForward() {
    if (m_playing && m_direction > 0) {
        setPlaying(false, 1);  // 已经在正放，再按 L 停播（Fusion 习惯）
    } else {
        setPlaying(true, 1);
    }
}
void TimelineBar::playReverse() {
    if (m_playing && m_direction < 0) {
        setPlaying(false, -1);
    } else {
        setPlaying(true, -1);
    }
}
void TimelineBar::stopPlayback() { setPlaying(false, m_direction); }

void TimelineBar::onStepFrame(int delta) {
    stepFrame(delta);
}

void TimelineBar::stepFrame(int delta) {
    if (m_total <= 0) {
        return;
    }
    const int before = m_frame;
    setFrame(m_frame + delta);
    if (m_frame != before) {
        emit frameChanged(m_frame);
    }
}

void TimelineBar::jumpFrames(int delta) { stepFrame(delta); }

void TimelineBar::onJumpToStart() { jumpToRangeStart(); }
void TimelineBar::onJumpToEnd() { jumpToRangeEnd(); }

void TimelineBar::jumpToRangeStart() {
    if (m_total <= 0) {
        return;
    }
    const int before = m_frame;
    setFrame(m_in);
    if (m_frame != before) {
        emit frameChanged(m_frame);
    }
}

void TimelineBar::jumpToRangeEnd() {
    if (m_total <= 0) {
        return;
    }
    const int before = m_frame;
    setFrame(m_out);
    if (m_frame != before) {
        emit frameChanged(m_frame);
    }
}

void TimelineBar::onLoopToggled(bool on) {
    Q_UNUSED(on)
    // 循环只改开关状态，播放到出点时 onTick 里按它决定是回入点还是停。
}

void TimelineBar::onRulerSeek(int frame) {
    const int before = m_frame;
    setFrame(frame);
    if (m_frame != before) {
        emit frameChanged(m_frame);
    }
}

void TimelineBar::onRulerRangeChanged(int inFrame, int outFrame) {
    const int before = m_frame;
    setRange(inFrame, outFrame);
    if (m_frame != before) {
        emit frameChanged(m_frame);
    }
    emit rangeChanged(m_in, m_out);
}

void TimelineBar::onTick() {
    if (m_in >= m_out) {
        setPlaying(false, m_direction);  // 单帧范围没得播
        return;
    }
    const int next = m_frame + m_direction;
    if (m_direction > 0 && next > m_out) {
        if (loop()) {
            setFrame(m_in);
            emit frameChanged(m_frame);
            return;
        }
        setFrame(m_out);
        emit frameChanged(m_frame);
        setPlaying(false, 1);
        return;
    }
    if (m_direction < 0 && next < m_in) {
        if (loop()) {
            setFrame(m_out);
            emit frameChanged(m_frame);
            return;
        }
        setFrame(m_in);
        emit frameChanged(m_frame);
        setPlaying(false, -1);
        return;
    }
    setFrame(next);
    emit frameChanged(m_frame);
}

}  // namespace PageShared
