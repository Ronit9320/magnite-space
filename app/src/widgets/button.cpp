#include "button.h"
#include "motion.h"
#include "theme.h"
#include <QEnterEvent>
#include <QFocusEvent>
#include <QPainter>
#include <QStyleOptionButton>
#include <QHelpEvent>
#include <QToolTip>
#include <QIcon>
#include <QTextLayout>
#include <QTextOption>

namespace {
constexpr int kWrapSlack=2;
// What Qt shows for a label with mnemonics: "&&" is one "&", a lone "&" only marks a shortcut.
QString withoutMnemonics(const QString &text) {
    QString out;
    for (int i=0;i<text.size();++i) {
        if (text[i]!=QLatin1Char('&')) { out+=text[i]; continue; }
        if (i+1<text.size() && text[i+1]==QLatin1Char('&')) { out+=QLatin1Char('&'); ++i; }
    }
    return out;
}
QTextOption wrappedTextOption() {
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    return option;
}
int wrappedTextHeight(const QString &text, const QFont &font, int width) {
    QTextLayout layout(text, font);
    layout.setTextOption(wrappedTextOption());
    layout.beginLayout();
    qreal height = 0;
    for (;;) {
        auto line = layout.createLine();
        if (!line.isValid()) break;
        line.setLineWidth(qMax(1, width));
        height += line.height();
    }
    layout.endLayout();
    return qCeil(height);
}
QColor mix(const QColor &a,const QColor &b,qreal t) {
    return QColor::fromRgbF(a.redF()+(b.redF()-a.redF())*t,a.greenF()+(b.greenF()-a.greenF())*t,
                           a.blueF()+(b.blueF()-a.blueF())*t,a.alphaF()+(b.alphaF()-a.alphaF())*t);
}
}
Button::Button(QWidget *parent) : Button(QString(),parent) {}
Button::Button(const QString &text,QWidget *parent) : QPushButton(text,parent) {
    setCursor(Qt::PointingHandCursor);
    auto policy=sizePolicy(); policy.setHeightForWidth(true); setSizePolicy(policy);
    setProperty("animatedComponent",true);
    m_hover=new MotionValue(this,[this](qreal) { update(); });
    connect(this,&QPushButton::pressed,this,qOverload<>(&QWidget::update));
    connect(this,&QPushButton::released,this,qOverload<>(&QWidget::update));
}
bool Button::isAnimating() const { return m_hover->running(); }
void Button::enterEvent(QEnterEvent *event) { QPushButton::enterEvent(event); m_hover->to(isEnabled()?1:0); }
void Button::leaveEvent(QEvent *event) { QPushButton::leaveEvent(event); m_hover->to(0); }
void Button::hideEvent(QHideEvent *event) { m_hover->snap(0); QPushButton::hideEvent(event); }
void Button::changeEvent(QEvent *event) {
    QPushButton::changeEvent(event);
    if (event->type()==QEvent::EnabledChange) m_hover->snap(0);
    // A new font or style changes how much room the label needs, so layouts must measure again.
    if (event->type()==QEvent::FontChange || event->type()==QEvent::StyleChange) updateGeometry();
    update();
}
QRect Button::labelRect() const {
    QStyleOptionButton option; initStyleOption(&option);
    const auto contents=style()->subElementRect(QStyle::SE_PushButtonContents,&option,this);
    // A flush label (a model name set as a link) starts exactly at the button's left edge, in line with the text around it.
    if (property("flushLabel").toBool()) return QRect(0,contents.top(),width(),contents.height()).intersected(rect().adjusted(0,2,0,-2));
    const int inset=isFlat() && text().isEmpty()?2:6;
    // An icon-only button centres its icon in the whole button: the text padding from the style sheet would
    // otherwise squeeze a 32px button's 18px icon down to a few pixels.
    if (text().isEmpty() && !icon().isNull()) return rect().adjusted(inset,2,-inset,-2);
    return contents.intersected(rect().adjusted(inset,2,-inset,-2));
}
int Button::heightForWidth(int width) const {
    ensurePolished();   // labelRect() depends on the theme sheet, which a window receives when it is polished
    if (!text().contains('\n') && !property("wordWrap").toBool()) return sizeHint().height();
    const auto content=labelRect();
    const int chrome=qMax(property("flushLabel").toBool()?0:12,this->width()-content.width());
    const int textWidth=qMax(1,width-chrome-(icon().isNull()?0:iconSize().width()+6));
    const int height=property("wordWrap").toBool() ? wrappedTextHeight(withoutMnemonics(text()), font(), textWidth+kWrapSlack) : fontMetrics().boundingRect(QRect(0,0,textWidth,16777215),Qt::TextWordWrap|Qt::TextWrapAnywhere|Qt::TextShowMnemonic,text()).height();
    return qMax(sizeHint().height(),height+qMax(8,this->height()-content.height()));
}
QSize Button::sizeHint() const {
    const QSize base=QPushButton::sizeHint();
    if (text().isEmpty() || text().contains('\n') || property("wordWrap").toBool()) return base;
    const int iconWidth=icon().isNull()?0:iconSize().width();
    const int gap=icon().isNull()?0:6;
    // What the style and the label inset leave around the content box.
    const int chrome=qMax(property("flushLabel").toBool()?0:12,width()-labelRect().width());
    const int needed=chrome+iconWidth+gap+fontMetrics().size(Qt::TextShowMnemonic,text()).width();
    return {qMax(base.width(),needed),base.height()};
}

bool Button::textFits() const {
    if (text().isEmpty() || text().contains('\n') || property("wordWrap").toBool()) return true;
    const int iconWidth=icon().isNull()?0:iconSize().width();
    const int gap=icon().isNull()?0:6;
    const int available=labelRect().width()-iconWidth-gap;
    return fontMetrics().size(Qt::TextShowMnemonic,text()).width()<=available;
}
bool Button::event(QEvent *event) {
    if (event->type()==QEvent::FocusIn) {
        const auto reason=static_cast<QFocusEvent *>(event)->reason();
        m_keyboardFocus=reason==Qt::TabFocusReason || reason==Qt::BacktabFocusReason || reason==Qt::ShortcutFocusReason;
    }
    if (event->type()==QEvent::ToolTip && m_truncated && toolTip().isEmpty()) {
        auto *help=static_cast<QHelpEvent *>(event);
        QToolTip::showText(help->globalPos(),text(),this);
        return true;
    }
    return QPushButton::event(event);
}
void Button::paintEvent(QPaintEvent *) {
    QStyleOptionButton option; initStyleOption(&option);
    QPainter painter(this); painter.setRenderHint(QPainter::Antialiasing);
    const auto name=objectName();
    const bool primary=property("primary").toBool() || name=="primaryBtn" || name=="cardPrimary" || name=="editSave";
    const bool danger=property("danger").toBool() || name=="destructiveBtn" || name=="cardDanger" || name=="cancelDownload" || name=="deleteAllChats";
    const bool ghost=isFlat() || name=="historyNew";
    const bool card = name == "docsCard" || name == "overviewTile" || name == "promptSuggestion";
    QColor base(primary?Theme::accentPrimary():danger?Theme::dangerFill():Theme::fieldFill());
    QColor hover(primary?Theme::accentHover():danger?Theme::dangerHover():Theme::fieldFillHover());
    // No outline: the fill sets the button apart. "activeOutline" is a field being typed in (the title bar's open search).
    QColor border(property("activeOutline").toBool() ? QColor(Theme::accentLabel()) : QColor(Qt::transparent));
    QColor ink(primary?Theme::accentText():danger?Theme::dangerText():property("accentInk").toBool()?Theme::accentLabel():Theme::textPrimary());
    if (property("floating").toBool()) { base=QColor(Theme::surfaceFill()); border=QColor(Theme::popupBorder()); }   // over the page's own text
    if (ghost) base.setAlpha(0);
    // "sidebarCard": light mode's field fill is almost the sidebar's own tone, so a card there lifts to the paper white.
    if (property("sidebarCard").toBool() && !Theme::isDark()) base=QColor(Theme::surfaceFill());
    QColor fill=mix(base,hover,m_hover->value());
    if (isDown()) fill=QColor(primary?Theme::accentActive():danger?Theme::dangerHover():Theme::surfaceFillActive());
    if (isCheckable() && isChecked()) { fill=QColor(primary?Theme::accentActive():Theme::surfaceFillActive()); }
    // "accentOn": something switched on (Knowledge, a model being compared): accent tint and text, so "on" is obvious at a glance.
    if (property("accentOn").toBool() && !primary) { fill=mix(QColor(Theme::accentSelectedFill()),hover,m_hover->value()*0.4); ink=QColor(Theme::accentLabel()); }
    if (!isEnabled()) { fill=QColor(Theme::insetBackground()); ink=QColor(Theme::textMuted()); border=QColor(Qt::transparent); if (ghost) { fill.setAlpha(0); border.setAlpha(0); } }
    // "quietFocus": focus that did not come from the keyboard (a dialog opening, a click) leaves no fill.
    if (hasFocus() && isEnabled() && (m_keyboardFocus || !property("quietFocus").toBool())) {
        if (!isDown() && !isChecked()) fill=hover;
        // Icon-only buttons get the neutral keyboard ring from KeyboardFocusRing, never an accent outline.
        if (m_keyboardFocus && !(text().isEmpty() && !icon().isNull())) border=QColor(primary?Theme::accentText():Theme::accentLabel());
    }
    // "noFill": a text link inside a larger clickable surface; the surface shows the hover instead.
    if (property("noFill").toBool()) fill.setAlpha(0);
    const QRectF bounds=QRectF(rect()).adjusted(1,1,-1,-1);
    painter.setBrush(fill);
    painter.setPen(card ? QPen(Qt::NoPen) : QPen(border, 1));
    const qreal radius=property("roundSend").toBool() ? bounds.height()/2.0 : Theme::cornerRadiusSmall();   // a round button
    painter.drawRoundedRect(bounds,radius,radius);
    // Apply the native stylesheet content box before laying out the label.
    // Calling CE_PushButtonLabel with the full widget rect bypasses QSS padding.
    const QRect content=labelRect();
    painter.save(); painter.setClipRect(content);
    if (isDown()) painter.translate(0,0.5);
    painter.setFont(font()); painter.setPen(ink);
    const bool rtl=layoutDirection()==Qt::RightToLeft;
    const bool multiline=text().contains('\n') || property("wordWrap").toBool();
    const bool leftAligned=name=="promptSuggestion" || name=="historyNew" || property("leftAligned").toBool();
    const int gap=icon().isNull() || text().isEmpty()?0:6;
    const int iconWidth=icon().isNull()?0:qMin(option.iconSize.width(),content.width());
    const int available=qMax(0,content.width()-iconWidth-gap);
    const QString display=multiline?text():fontMetrics().elidedText(text(),Qt::ElideRight,available,Qt::TextShowMnemonic);
    m_truncated=property("wordWrap").toBool() ? wrappedTextHeight(withoutMnemonics(display), font(), available+kWrapSlack)>content.height() : multiline ? fontMetrics().boundingRect(QRect(0,0,available,16777215),Qt::TextWordWrap|Qt::TextWrapAnywhere|Qt::TextShowMnemonic,display).height()>content.height() : display!=text();
    const int textWidth=qMin(available,fontMetrics().size(Qt::TextShowMnemonic,display).width());
    const int groupWidth=iconWidth+gap+textWidth;
    int start=leftAligned?(rtl?content.right()-groupWidth+1:content.left()):content.left()+(content.width()-groupWidth)/2;
    QRect textRect=content;
    if (!icon().isNull()) {
        const int ix=rtl?start+textWidth+gap:start;
        icon().paint(&painter,QRect(ix,content.center().y()-option.iconSize.height()/2,iconWidth,option.iconSize.height()),Qt::AlignCenter,
                     isEnabled()?QIcon::Normal:QIcon::Disabled,isChecked()?QIcon::On:QIcon::Off);
        textRect=QRect(rtl?start:ix+iconWidth+gap,content.top(),textWidth,content.height());
    }
    const int mnemonic=style()->styleHint(QStyle::SH_UnderlineShortcut,nullptr,this)?Qt::TextShowMnemonic:Qt::TextHideMnemonic;
    const int align=leftAligned?(rtl?Qt::AlignRight:Qt::AlignLeft):Qt::AlignHCenter;
    if (property("wordWrap").toBool()) {
        auto textOption = wrappedTextOption();
        textOption.setAlignment(Qt::Alignment::fromInt(Qt::AlignVCenter | align));
        // A line that fits to within a pixel stays on one line (the slack is inside the button's own padding).
        QRectF wrapRect(textRect);
        if (rtl) wrapRect.adjust(-kWrapSlack,0,0,0); else wrapRect.adjust(0,0,kWrapSlack,0);
        painter.drawText(wrapRect, withoutMnemonics(display), textOption);
    } else {
        painter.drawText(textRect,Qt::AlignVCenter|align|mnemonic|(multiline?(Qt::TextWordWrap|Qt::TextWrapAnywhere):Qt::TextSingleLine),display);
    }
    painter.restore();
}
