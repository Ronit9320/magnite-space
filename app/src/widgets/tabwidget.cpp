#include "tabwidget.h"
#include "motion.h"
#include "theme.h"
#include <QPainter>
#include <QStyleOptionTab>
#include <QIcon>

SegmentedTabBar::SegmentedTabBar(QWidget *parent) : QTabBar(parent) {
    m_motion=new MotionValue(this,[this](qreal value) {
        m_indicator=QRectF(m_from.topLeft()+(m_to.topLeft()-m_from.topLeft())*value,
                          m_from.size()+(m_to.size()-m_from.size())*value); update();
    });
    setDrawBase(false); setExpanding(false); setElideMode(Qt::ElideRight); setUsesScrollButtons(true);
    connect(this,&QTabBar::currentChanged,this,[this] { selectIndicator(isVisible()); });
}
QSize SegmentedTabBar::tabSizeHint(int index) const {
    if (property("underline").toBool()) return {qMax(42,fontMetrics().horizontalAdvance(tabText(index))+22),36};
    const int icon=tabIcon(index).isNull()?0:iconSize().width()+6;
    const QString badge=tabData(index).toString();
    const int badgeWidth=badge.isEmpty()?0:badgeSize(badge).width()+7;
    return {qMax(76,fontMetrics().size(Qt::TextShowMnemonic,tabText(index)).width()+32+icon+badgeWidth),property("compact").toBool()?28:qMax(36,fontMetrics().height()+12)};
}
QSize SegmentedTabBar::badgeSize(const QString &text) const {
    QFont small(font()); small.setPixelSize(qMax(9,font().pixelSize()>0?font().pixelSize()-2:11)); small.setWeight(QFont::DemiBold);
    const QFontMetrics metrics(small);
    const int height=metrics.height()+2;
    return {qMax(height,metrics.horizontalAdvance(text)+8),height};
}
void SegmentedTabBar::setTabBadge(int index,const QString &text) {
    if (tabData(index).toString()==text) return;
    setTabData(index,text);
    setTabToolTip(index,text.isEmpty()?QString():tabText(index)+" · "+text);
    setAccessibleTabName(index,text.isEmpty()?tabText(index):tabText(index)+", "+text);
    setTabText(index,tabText(index));   // re-measures the tabs (the badge changes the width)
}
QString SegmentedTabBar::tabBadge(int index) const { return tabData(index).toString(); }
bool SegmentedTabBar::isAnimating() const { return m_motion->running(); }
void SegmentedTabBar::selectIndicator(bool animate) {
    if (currentIndex()<0 || !tabRect(currentIndex()).isValid()) return;
    m_from=m_indicator.isValid()?m_indicator:QRectF(tabRect(currentIndex()).adjusted(3,3,-3,-3));
    m_to=tabRect(currentIndex()).adjusted(3,3,-3,-3);
    m_motion->snap(0); m_motion->to(1,animate,Theme::motionStandardMs());
}
void SegmentedTabBar::resizeEvent(QResizeEvent *event) { QTabBar::resizeEvent(event); selectIndicator(false); }
void SegmentedTabBar::tabLayoutChange() { QTabBar::tabLayoutChange(); if (m_motion) selectIndicator(false); }
void SegmentedTabBar::hideEvent(QHideEvent *event) { m_motion->snap(1); QTabBar::hideEvent(event); }
void SegmentedTabBar::paintEvent(QPaintEvent *) {
    QPainter painter(this); painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(QColor(Theme::insetBackground())); painter.setPen(Qt::NoPen);
    const bool underline=property("underline").toBool();
    if (property("outlined").toBool() && !underline) {
        // A bordered group on the page colour (Models header): the outline carries the shape.
        painter.setBrush(Qt::NoBrush); painter.setPen(QPen(QColor(Theme::controlBorder()),1));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5,0.5,-0.5,-0.5),10,10);
    } else if (underline) {
        painter.setPen(QPen(QColor(Theme::divider()),1));
        painter.drawLine(0,height()-1,width(),height()-1);
    } else painter.drawRoundedRect(QRectF(rect()).adjusted(0.5,0.5,-0.5,-0.5),10,10);
    if (m_indicator.isValid()) {
        painter.setBrush(QColor(Theme::fieldFillHover())); painter.setPen(Qt::NoPen);
        if (underline) {
            painter.setPen(QPen(QColor(Theme::accentPrimary()),2));
            painter.drawLine(QPointF(m_indicator.left(),height()-1),QPointF(m_indicator.right(),height()-1));
        } else painter.drawRoundedRect(m_indicator,7,7);
    }
    for (int index=0;index<count();++index) {
        const QRect area=tabRect(index).adjusted(underline?6:12,3,underline?-6:-12,-3);
        const QColor ink(!isTabEnabled(index)?Theme::textMuted():index==currentIndex()?Theme::textPrimary():Theme::textSecondary());
        painter.save(); painter.setClipRect(area); painter.setPen(ink); painter.setFont(font());
        QRect label=area;
        if (!tabIcon(index).isNull()) {
            const bool rtl=layoutDirection()==Qt::RightToLeft;
            const QRect iconRect(rtl?area.right()-iconSize().width()+1:area.left(),area.center().y()-iconSize().height()/2,iconSize().width(),iconSize().height());
            tabIcon(index).paint(&painter,iconRect,Qt::AlignCenter,isTabEnabled(index)?QIcon::Normal:QIcon::Disabled);
            if (rtl) label.setRight(iconRect.left()-6); else label.setLeft(iconRect.right()+7);
        }
        const QString badge=tabData(index).toString();
        if (!badge.isEmpty()) {
            // A count beside the label ("Downloads ①"): accent fill, dark ink, after the text.
            const QSize size=badgeSize(badge);
            const int textWidth=qMin(label.width()-size.width()-7,fontMetrics().horizontalAdvance(tabText(index)));
            const int left=label.center().x()-(textWidth+7+size.width())/2;
            const QRectF pill(left+textWidth+7,label.center().y()-size.height()/2.0+0.5,size.width(),size.height());
            painter.setPen(Qt::NoPen); painter.setBrush(QColor(Theme::accentPrimary()));
            painter.drawRoundedRect(pill,size.height()/2.0,size.height()/2.0);
            QFont small(font()); small.setPixelSize(qMax(9,font().pixelSize()>0?font().pixelSize()-2:11)); small.setWeight(QFont::DemiBold);
            painter.setFont(small); painter.setPen(QColor(Theme::accentText()));
            painter.drawText(pill,Qt::AlignCenter,badge);
            painter.setFont(font()); painter.setPen(ink);
            label=QRect(left,label.top(),textWidth,label.height());
        }
        const int mnemonic=style()->styleHint(QStyle::SH_UnderlineShortcut,nullptr,this)?Qt::TextShowMnemonic:Qt::TextHideMnemonic;
        const auto text=fontMetrics().elidedText(tabText(index),Qt::ElideRight,label.width(),Qt::TextShowMnemonic);
        painter.drawText(label,Qt::AlignCenter|Qt::TextSingleLine|mnemonic,text);
        painter.restore();
    }
}
TabWidget::TabWidget(QWidget *parent) : QTabWidget(parent) { setTabBar(new SegmentedTabBar(this)); }
void TabWidget::paintEvent(QPaintEvent *event) {
    QTabWidget::paintEvent(event);
    if (!property("fullRule").toBool() || !tabBar()->isVisible()) return;
    // A divider under the tabs across the whole widget, not only under the tab bar (the bar may be inset).
    QPainter painter(this);
    painter.setPen(QPen(QColor(Theme::divider()),1));
    const int y=tabBar()->geometry().bottom();
    painter.drawLine(0,y,width(),y);
}
