#pragma once

// 右边参数面板的卡片 + 滑条行 + 行布局助手。
// 从 mattebox_page_shared.h/.cpp 里拆出来单独成文件；
// makeFullWidthRow / switchRow 原来是抠像页里的局部 lambda，
// 导出页也要用，现在是公用的，只留这一份。

#include <QGroupBox>
#include <QLayout>
#include <QString>
#include <QVBoxLayout>
#include <functional>

class QLabel;
class ScaleSlider;
class QWidget;

namespace PageShared {

class Switch;

// ------------------------------------------------------------------ 界面重设计
// （CC 2026-12-10 晚上批准）：画面最大、参数进卡片、A/B 擦除是默认查看方式。
//
// - makeParamCard：右边参数面板的一张卡（一个功能一张卡，标题栏 +
//   圆角边框，卡和卡之间留空；标题行是小箭头 + 标题字，点一下收起/展开卡身，
//   只藏参数，不改值、不禁用）。
//   contentOut 是卡身里的布局，参数行往它里面加。
//   第 4 轮收紧：卡内边距和行距按参考图密度收小（之前太松）。
QGroupBox *makeParamCard(const QString &title, QWidget *parent,
                         QVBoxLayout **contentOut);
// 滑杆参数行（第 3 轮：两段式——上行标签+数值、中间细滑条通栏、
// 下行最小/最大值小字；返回 QLayout*，调用方只管 addLayout）。
// format 为空时数值显示为“数字 + 单位”（如 10px、3帧）；
// 传了 format 就按它显示（如平滑强度 0-100 存成 0.55）。
// valueOut 不为空时回填数值标签（调用方想一起置灰它时用）。
// 第 4 轮：滑条是模板 ScaleSlider（Purpose::Palette：细滑条、无刻度数字），
// 不是原生 QSlider；页面传进来的滑条指针类型也跟着改成 ScaleSlider*。
QLayout *makeSliderRow(const QString &label, int min, int max, int step,
                       int value, const QString &unit, const QString &tooltip,
                       ScaleSlider **out, QLabel **valueOut = nullptr,
                       const std::function<QString(int)> &format = {});
// 下拉框占整行宽（标签在上面、框在下面），别和标签挤一行——
// 以前“预设”那行框只有 150 像素，长名字被截断。
// 原来是抠像页里的局部 lambda（mattebox_page_matte.cpp:185-197），
// 导出页的格式/位深/压缩行也要用，提成公用的。
void makeFullWidthRow(QVBoxLayout *card, const QString &label,
                      QWidget *control, const QString &tooltip);
// 开关行：中文标签左、开关右对齐。原来是抠像页里的局部 lambda
// （mattebox_page_matte.cpp:112-130），提成公用的。
QHBoxLayout *switchRow(const QString &label, Switch *sw,
                       const QString &tooltip);

}  // namespace PageShared
