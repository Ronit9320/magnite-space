#pragma once
#include <QTabWidget>
#include <QTabBar>
class MotionValue;

class SegmentedTabBar : public QTabBar {
    Q_OBJECT
public:
    explicit SegmentedTabBar(QWidget *parent=nullptr);
    bool isAnimating() const;
    // A small accent count after a tab's label (empty: none). Kept in the tab's data.
    void setTabBadge(int index,const QString &text);
    QString tabBadge(int index) const;
protected:
    QSize tabSizeHint(int index) const override;
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void hideEvent(QHideEvent *) override;
    void tabLayoutChange() override;
private:
    QSize badgeSize(const QString &text) const;
    void selectIndicator(bool animate);
    MotionValue *m_motion;
    QRectF m_from, m_to, m_indicator;
};
class TabWidget : public QTabWidget {
    Q_OBJECT
public:
    explicit TabWidget(QWidget *parent=nullptr);
protected:
    void paintEvent(QPaintEvent *event) override;   // property "fullRule": a divider under the tabs, edge to edge
};
