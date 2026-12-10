#include "side_navigation.h"
#include <QVariantAnimation>
#include <QSignalBlocker>
#include <QHideEvent>
#include <QStringList>

namespace {const QStringList pageKeys{"import","select","matte","refine","export","template"};}
QString SideNavigation::pageKey(int page){return pageKeys.value(page,"import");}
int SideNavigation::pageFromKey(const QString &key){const int page=pageKeys.indexOf(key);return page<0?ImportPage:page;}
#include "activity_sweep.h"
#include "popup_surface.h"
#include "../theme/theme.h"
#include "../theme/pixel_paint.h"
#include "../theme/raster_icons.h"
#include "../theme/icons.h"
#include <QAbstractButton>
#include <QEvent>
#include <QPainter>
#include <QVBoxLayout>

namespace {
// One painted button implementation owns hover, selection and compact layout.
class NavigationButton final : public QAbstractButton {
public:
  // MatteBox 的导航按钮：6 个页面 + 左下角设置按钮（模型管理）。
  enum Kind { Import, Select, Matte, Refine, Export, TemplateDemo, Settings };
  NavigationButton(Kind kind, const QString &label, QWidget *parent)
      : QAbstractButton(parent), m_kind(kind) {
    PopupSurface::trackHover(this);
    setProperty("scaleManaged", true);
    setText(label);
    setAccessibleName(label);
    setToolTip(label);
    setProperty("toolTipPlacement","right");
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }
  bool compact = false;
  PixelPaint::ButtonMaterial material=PixelPaint::ButtonMaterial::Flat;
  bool attention=false;
  ActivitySweep *sweep=nullptr;
  bool selectionSliding=false;
protected:
  void nextCheckState() override {} // setCurrentPage owns the checked state.
  bool event(QEvent *event) override {
    if (event->type() == QEvent::Enter || event->type() == QEvent::Leave)
      update();
    return QAbstractButton::event(event);
  }
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool glass=PixelPaint::isGlassMaterial(material);
    if (!isEnabled()&&!glass) p.setOpacity(0.42);
    const auto d = [](qreal v) { return Theme::dp(v); };
    const qreal radius=PixelPaint::materialRadius(rect(),d(5),material);
    const bool hovered=PopupSurface::pointerOver(this);
    QColor foreground = Theme::navigationTextColor(isChecked(),hovered,isDown());
    const QColor fill = attention?(isDown()?Theme::dangerColor().darker(120):hovered?Theme::dangerColor().lighter(112):Theme::dangerColor()):Theme::navigationFill(isChecked(),hovered,isDown());
    if(attention)foreground=Qt::white;
    if(glass)foreground=PixelPaint::glassButton(p,rect(),radius,attention?Theme::dangerColor():Theme::accent,
        {isEnabled(),hovered,isDown(),isChecked(),false},material);
    else if(!selectionSliding||attention)PixelPaint::roundedSurface(p, QRectF(rect()), d(5), fill);
    if(sweep)sweep->paint(p,rect(),radius,fill,.52,23);
    if (isChecked() && !compact)
      PixelPaint::roundedSurface(p, QRectF(d(4), (height()-d(20))/2, d(3), d(20)),
                                 d(1.5), attention?QColor(Qt::white):Theme::accent);
    const qreal iconSize=Theme::chromeIconSize();
    const qreal x = compact ? (width()-iconSize)/2 : d(11);
    const qreal y = (height()-iconSize)/2;
    // 图标名走模板的 RasterIcons 符号表：folder（导入）、people（粗选）、
    // eye（抠像）、details（精修）、share（导出）、folder（模板演示）、
    // settings（设置按钮）。
    const QString icon=m_kind==Import?"folder":m_kind==Select?"people":m_kind==Matte?"eye":m_kind==Refine?"details":m_kind==Export?"share":m_kind==TemplateDemo?"folder":"settings";
    const bool lightGlyph=attention||((glass||(Theme::dark&&isChecked()))?Theme::relativeLuminance(foreground)>.5:Theme::dark);
    {
      const auto image=RasterIcons::symbol(icon,lightGlyph,qRound(iconSize*devicePixelRatioF()),foreground);
      p.setRenderHint(QPainter::SmoothPixmapTransform);
      p.drawPixmap(QRectF(x,y,iconSize,iconSize),image,QRectF(image.rect()));
    }
    if (!compact) {
      p.setFont(Theme::font(13, isChecked() ? QFont::DemiBold : QFont::Normal));
      p.setPen(foreground);
      const QRect label(d(36), 0, qMax(0, width()-d(44)), height());
      p.drawText(label, Qt::AlignVCenter | Qt::AlignLeft,
                 p.fontMetrics().elidedText(text(), Qt::ElideRight, label.width()));
    }
    if (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange))
      PixelPaint::roundedSurface(p, QRectF(rect()).adjusted(d(2),d(2),-d(2),-d(2)),
                                 glass?qMax(0.,radius-d(2)):d(4), Qt::transparent, Theme::accent);
  }
private:
  Kind m_kind;
};
}

SideNavigation::SideNavigation(QWidget *parent) : QWidget(parent), m_layout(new QVBoxLayout(this)) {
  setProperty("scaleManaged", true);
  // MatteBox 的 6 个页：导入 / 粗选 / 抠像 / 精修 / 导出 / 模板演示。
  m_pages[0] = new NavigationButton(NavigationButton::Import, QString::fromUtf16(u"\u5bfc\u5165"), this);
  m_pages[1] = new NavigationButton(NavigationButton::Select, QString::fromUtf16(u"\u7c97\u9009"), this);
  m_pages[2] = new NavigationButton(NavigationButton::Matte, QString::fromUtf16(u"\u62a0\u50cf"), this);
  m_pages[3] = new NavigationButton(NavigationButton::Refine, QString::fromUtf16(u"\u7cbe\u4fee"), this);
  m_pages[4] = new NavigationButton(NavigationButton::Export, QString::fromUtf16(u"\u5bfc\u51fa"), this);
  m_pages[5] = new NavigationButton(NavigationButton::TemplateDemo, QString::fromUtf16(u"\u6a21\u677f\u6f14\u793a"), this);
  for (int i:{ImportPage,SelectPage,MattePage,RefinePage,ExportPage,TemplateDemoPage}) {
    m_pages[i]->setCheckable(true);
    m_pages[i]->setObjectName(QStringLiteral("navigationPage%1").arg(i));
    auto *slot=new QWidget(this);m_pageSlots[i]=slot;slot->setAutoFillBackground(false);
    auto *slotLayout=new QVBoxLayout(slot);slotLayout->setContentsMargins(0,0,0,0);slotLayout->setSpacing(0);
    slotLayout->setSizeConstraint(QLayout::SetNoConstraint);slotLayout->setAlignment(Qt::AlignTop);
    slotLayout->addWidget(m_pages[i]);m_layout->addWidget(slot);
    auto policy=m_pages[i]->sizePolicy();policy.setRetainSizeWhenHidden(true);m_pages[i]->setSizePolicy(policy);
    connect(m_pages[i], &QAbstractButton::clicked, this, [this,i] {
      setCurrentPage(i);
      emit pageRequested(i);
    });
  }
  m_layout->addStretch();
  // 左下角设置按钮（模型管理）：不是页面，点它打开模型管理窗口
  //（主窗口用 ChildWindowHost 打开）。
  m_settingsButton = new NavigationButton(NavigationButton::Settings, QString::fromUtf16(u"\u8bbe\u7f6e"), this);
  m_settingsButton->setObjectName(QStringLiteral("navigationSettings"));
  m_layout->addWidget(m_settingsButton);
  connect(m_settingsButton, &QAbstractButton::clicked, this, [this] {
    emit settingsRequested();
  });
  m_pages[0]->setChecked(true);
  connect(qobject_cast<Theme::Notifier *>(Theme::notifier()), &Theme::Notifier::scaleChanged,
          this, [this](int) { refreshMetrics(); });
  refreshMetrics();
}
void SideNavigation::setMaterial(PixelPaint::ButtonMaterial material){
  if(PixelPaint::isGlassMaterial(material)&&m_selectionSlide.active())stopSelectionMotion();
  for(auto *button:m_pages){static_cast<NavigationButton *>(button)->material=material;button->update();}
}
void SideNavigation::setCurrentPage(int page) {
  if (!pageAvailable(page)||page==m_currentPage) return;
  const auto previous=static_cast<NavigationButton *>(m_pages[m_currentPage]);
  const auto next=static_cast<NavigationButton *>(m_pages[page]);
  const auto from=selectionBounds(m_currentPage);
  const bool slide=isVisible()&&!window()->isMinimized()&&previous->isVisible()&&next->isVisible()&&
      !PixelPaint::isGlassMaterial(next->material)&&!previous->attention&&!next->attention;
  m_currentPage = page;
  for(int i=0;i<PageCount;++i){
    auto *button=static_cast<NavigationButton *>(m_pages[i]);
    button->selectionSliding=slide;
    button->setChecked(i==page);
    button->update();
  }
  if(!slide)stopSelectionMotion();
  else m_selectionSlide.start(this,"navigationSelectionMotion",from,
      [this]{return selectionBounds(m_currentPage);},[this]{stopSelectionMotion();});
}
QRectF SideNavigation::selectionBounds(int page) const{
  auto *button=m_pages[page];
  return QRectF(button->mapTo(this,QPoint()),button->size());
}
void SideNavigation::stopSelectionMotion(){
  m_selectionSlide.stop(this);
  for(auto *pageButton:m_pages){
    auto *button=static_cast<NavigationButton *>(pageButton);
    button->selectionSliding=false;
    button->update();
  }
}
bool SideNavigation::pageAvailable(int page)const{return page>=0&&page<PageCount&&m_available[page];}
void SideNavigation::setPageAvailable(int page,bool available){
  if(page<0||page>=PageCount||m_available[page]==available)return;
  m_available[page]=available;
  m_pages[page]->setEnabled(available);
  if(!isVisible()||!window()->isVisible()){
    if(auto *motion=m_pageMotion[page]){motion->stop();motion->deleteLater();m_pageMotion[page]=nullptr;}
    m_pageReveal[page]=available?1.:0.;m_pageSlots[page]->setFixedHeight(qRound((m_pages[page]->height()+Theme::dp(4))*m_pageReveal[page]));m_pageSlots[page]->setVisible(available);return;
  }
  auto *motion=m_pageMotion[page];
  if(!motion){
    motion=new QVariantAnimation(this);m_pageMotion[page]=motion;
    motion->setDuration(220);motion->setEasingCurve(QEasingCurve::InOutCubic);
    connect(motion,&QVariantAnimation::valueChanged,this,[this,page](const QVariant &value){m_pageReveal[page]=value.toReal();m_pageSlots[page]->setFixedHeight(qRound((m_pages[page]->height()+Theme::dp(4))*m_pageReveal[page]));});
    connect(motion,&QVariantAnimation::finished,this,[this,page,motion]{
      if(m_pageMotion[page]!=motion)return;
      m_pageReveal[page]=m_available[page]?1.:0.;m_pageSlots[page]->setFixedHeight(qRound((m_pages[page]->height()+Theme::dp(4))*m_pageReveal[page]));
      m_pageSlots[page]->setVisible(m_available[page]);m_pageMotion[page]=nullptr;motion->deleteLater();
    });
  }
  motion->stop();m_pageSlots[page]->show();
  {const QSignalBlocker configuring(motion);motion->setStartValue(m_pageReveal[page]);motion->setEndValue(available?1.:0.);}
  motion->start();
}
void SideNavigation::setUpdateSnapshot(const UpdateProtocol::UpdateSnapshot &) {
  // MatteBox：更新提醒走 Python 桥（Phase 2），不在导航里挂模板的
  // UpdateController。空实现，只为让模板演示窗口 TemplateWindow 还能编译。
}
void SideNavigation::setCollapsed(bool collapsed) {
  if (m_collapsed == collapsed) return;
  emit collapsedAboutToChange();
  m_collapsed = collapsed;
  refreshMetrics();
  emit collapsedChanged(collapsed);
}
void SideNavigation::toggleCollapsed() { setCollapsed(!m_collapsed); }
void SideNavigation::setWidthDragActive(bool active){m_widthDragActive=active;refreshMetrics();}
void SideNavigation::setWidthTransitionActive(bool active){
  if(m_widthTransitionActive==active)return;
  m_widthTransitionActive=active;
  auto policy=sizePolicy();policy.setHorizontalPolicy(active?QSizePolicy::Ignored:QSizePolicy::Preferred);setSizePolicy(policy);
  refreshMetrics();
}
int SideNavigation::expandedWidth() const { return Theme::dp(m_expandedDesignWidth); }
void SideNavigation::rememberExpandedWidth(int width) {
  if (!m_collapsed)
    m_expandedDesignWidth = qBound(qreal(120), width / Theme::scaleFactor(), qreal(360));
}
void SideNavigation::refreshMetrics() {
  setMinimumWidth(m_widthTransitionActive?0:Theme::dp(m_widthDragActive||m_collapsed ? 44 : 120));
  setMaximumWidth(Theme::dp(!m_widthDragActive&&!m_widthTransitionActive&&m_collapsed ? 44 : 360));
  const int margin = Theme::dp(4);
  const int horizontalMargins = Theme::dp(9);
  const int leftMargin = horizontalMargins / 2;
  const int rightMargin = horizontalMargins - leftMargin;
  m_layout->setContentsMargins(leftMargin, margin, rightMargin, margin);
  m_layout->setSpacing(0);
  for (int i=0;i<PageCount;++i) {auto *button=m_pages[i];
    static_cast<NavigationButton *>(button)->compact = m_collapsed;
    // Derive both axes from the same rounded physical layout width. Rounding
    // the button independently can differ by a pixel from the layout width.
    button->setFixedHeight(m_collapsed?qMax(0,Theme::dp(44)-horizontalMargins):Theme::dp(36));
    m_pageSlots[i]->setFixedHeight(qRound((m_pages[i]->height()+Theme::dp(4))*m_pageReveal[i]));
    button->update();
  }
  // 左下角设置按钮跟页面按钮用同样的折叠/高度规矩。
  if (m_settingsButton) {
    static_cast<NavigationButton *>(m_settingsButton)->compact = m_collapsed;
    m_settingsButton->setFixedHeight(m_collapsed?qMax(0,Theme::dp(44)-horizontalMargins):Theme::dp(36));
    m_settingsButton->update();
  }
  // Hidden navigation still owns semantic command slots used by boundary tips.
  m_layout->invalidate();m_layout->activate();
  m_layout->setGeometry(QRect(QPoint(),size().expandedTo(m_layout->sizeHint())));
  updateGeometry();
  update();
}
void SideNavigation::hideEvent(QHideEvent *event){
  stopSelectionMotion();
  for(int i=0;i<PageCount;++i)if(auto *motion=m_pageMotion[i]){
    motion->stop();motion->deleteLater();m_pageMotion[i]=nullptr;m_pageReveal[i]=m_available[i]?1.:0.;
    m_pageSlots[i]->setFixedHeight(qRound((m_pages[i]->height()+Theme::dp(4))*m_pageReveal[i]));m_pageSlots[i]->setVisible(m_available[i]);
  }
  QWidget::hideEvent(event);
}
void SideNavigation::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::SmoothPixmapTransform);
  Theme::paintField(p,rect(),this);
  if(m_selectionSlide.active())
    PixelPaint::roundedSurface(p,m_selectionSlide.frame(),Theme::dp(5),Theme::navigationFill(true,false,false));
}
