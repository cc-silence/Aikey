#pragma once
#include <QWidget>
#include "selection_slide.h"
class QActionGroup;
class ActionButton;

class SegmentedControl final : public QWidget {
  Q_OBJECT
public:
  explicit SegmentedControl(const QStringList &labels, QWidget *parent = nullptr);
  int currentIndex() const;
  void setCurrentIndex(int index);
signals:
  void activated(int index);
protected:
  void paintEvent(QPaintEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;
private:
  QActionGroup *m_group;
  QList<ActionButton *> m_buttons;
  SelectionSlide m_selectionSlide;
  int m_presentedIndex=-1;
  void stopSelectionMotion();
};
