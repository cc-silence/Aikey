// MatteBox：左侧导航。模板的 SideNavigation 是共享控件（一个公开 owner），
// 这里按 MatteBox 的页面扩展它，而不是另造一个导航。
// 改动（相对模板）：
//   - Page 从模板演示的 6 页改成 MatteBox 的 6 页：导入 / 粗选 / 抠像 /
//     精修 / 导出 / 模板演示。图标只用模板已有的符号：folder（导入）、
//     people（粗选）、eye（抠像）、details（精修）、share（导出）、
//     folder（模板演示）。
//   - 左下角设置按钮：不在 Page 里，点它发 settingsRequested()，
//     主窗口用 ChildWindowHost 打开模型管理窗口。
//   - 删掉模板演示的更新提醒（setUpdateSnapshot / NoticeTip）：MatteBox 的
//     更新提醒走 Python 桥（Phase 2），不在导航里挂模板的 UpdateController。
//     setUpdateSnapshot 只留一个空实现，让模板演示窗口 TemplateWindow 还能编译。

#pragma once
#include <QWidget>
#include "selection_slide.h"
#include "../theme/pixel_paint.h"

class QAbstractButton;
class QVBoxLayout;
class QVariantAnimation;
class QHideEvent;
namespace UpdateProtocol {struct UpdateSnapshot;}

class SideNavigation final : public QWidget {
  Q_OBJECT
  Q_PROPERTY(bool collapsed READ isCollapsed WRITE setCollapsed NOTIFY collapsedChanged)
public:
  static constexpr int CompactDesignWidth=44;
  enum Page { ImportPage, SelectPage, MattePage, RefinePage, ExportPage, TemplateDemoPage, PageCount };
  explicit SideNavigation(QWidget *parent = nullptr);
  bool isCollapsed() const { return m_collapsed; }
  int currentPage() const { return m_currentPage; }
  static QString pageKey(int page);
  static int pageFromKey(const QString &key);
  int expandedWidth() const;
  void setMaterial(PixelPaint::ButtonMaterial);
  void rememberExpandedWidth(int width);
  void setWidthDragActive(bool active);
  void setWidthTransitionActive(bool active);
  bool widthDragActive() const { return m_widthDragActive; }
  // MatteBox：更新提醒走 Python 桥（Phase 2）。空实现，只为让模板演示窗口
  // TemplateWindow 还能编译；MatteBoxMainWindow 不调用它。
  void setUpdateSnapshot(const UpdateProtocol::UpdateSnapshot &);
  void setPageAvailable(int page,bool available);
  bool pageAvailable(int page)const;
public slots:
  void setCurrentPage(int page);
  void setCollapsed(bool collapsed);
  void toggleCollapsed();
signals:
  void pageRequested(int page);
  // 左下角设置按钮被点（不是页面切换）。
  void settingsRequested();
  void collapsedChanged(bool collapsed);
  void collapsedAboutToChange();
protected:
  void paintEvent(QPaintEvent *) override;
  void hideEvent(QHideEvent *) override;
private:
  void refreshMetrics();
  void stopSelectionMotion();
  QRectF selectionBounds(int page) const;
  QVBoxLayout *m_layout;
  QAbstractButton *m_pages[PageCount];
  // 左下角设置按钮（打开模型管理）：不是页面，不参与 setCurrentPage；
  // 点它发 settingsRequested()。
  QAbstractButton *m_settingsButton = nullptr;
  QWidget *m_pageSlots[PageCount];
  QVariantAnimation *m_pageMotion[PageCount]={};
  SelectionSlide m_selectionSlide;
  qreal m_pageReveal[PageCount]={1,1,1,1,1,1};
  bool m_available[PageCount]={true,true,true,true,true,true};
  bool m_collapsed = false;
  bool m_widthDragActive = false;
  bool m_widthTransitionActive = false;
  int m_currentPage = 0;
  qreal m_expandedDesignWidth = 180;
};
