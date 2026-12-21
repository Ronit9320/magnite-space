#include "panels/hubdetailpage.h"
#include "theme.h"

#include "widgets/button.h"
#include "widgets/tabwidget.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>

HubElideLabel::HubElideLabel(const QString &objectName, QWidget *parent) : QLabel(parent) {
    setObjectName(objectName);
    setTextFormat(Qt::PlainText);
    setWordWrap(false);
    setMinimumWidth(0);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
}

void HubElideLabel::setFullText(const QString &text) {
    m_full = text;
    setAccessibleName(text);
    refit();
}

QSize HubElideLabel::sizeHint() const {
    return {fontMetrics().horizontalAdvance(m_full) + 2, QLabel::sizeHint().height()};
}

QSize HubElideLabel::minimumSizeHint() const { return {0, QLabel::minimumSizeHint().height()}; }

void HubElideLabel::resizeEvent(QResizeEvent *event) {
    QLabel::resizeEvent(event);
    refit();
}

void HubElideLabel::changeEvent(QEvent *event) {
    QLabel::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) refit();
}

void HubElideLabel::refit() {
    const int room = contentsRect().width();
    const QString shown = room > 0 ? fontMetrics().elidedText(m_full, Qt::ElideRight, room) : m_full;
    if (shown != text()) setText(shown);
    // Elided, the tooltip carries the whole text; whole, it carries the fit tip (or nothing).
    setToolTip(shown == m_full ? m_fitTip : m_full);
}

namespace {
class TabPage : public QWidget {
public:
    using QWidget::QWidget;
    QSize sizeHint() const override { return isHidden() ? QSize(0, 0) : QWidget::sizeHint(); }
    QSize minimumSizeHint() const override { return isHidden() ? QSize(0, 0) : QWidget::minimumSizeHint(); }
    int heightForWidth(int width) const override { return isHidden() ? 0 : QWidget::heightForWidth(width); }
};
}

HubDetailPage::HubDetailPage(const QString &backText, QWidget *parent) : QWidget(parent) {
    setObjectName("hubDetailPage");
    // Edge to edge (MD4: the divider under the tabs spans the page); the header and each tab inset 24px.
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 16);
    outer->setSpacing(0);
    auto *header = new QWidget(this);
    header->setObjectName("hubDetailHeader");
    auto *layout = new QVBoxLayout(header);
    layout->setContentsMargins(24, 14, 24, 0);
    layout->setSpacing(10);
    outer->addWidget(header);
    auto *top = new QHBoxLayout;
    top->setSpacing(8);
    auto *back = new Button(backText, this);
    back->setFlat(true);
    back->setProperty("themeIcon", "chevron-left");
    back->setIcon(Theme::coloredIcon("chevron-left", QColor(Theme::textSecondary()), 14));
    back->setIconSize(QSize(14, 14));
    back->setObjectName("hubBack");
    back->setAutoDefault(false);
    m_back = back;
    top->addWidget(back);
    top->addStretch(1);
    m_actions = new QHBoxLayout;
    m_actions->setSpacing(8);
    top->addLayout(m_actions);
    layout->addLayout(top);
    m_titleRow = new QHBoxLayout;
    m_titleRow->setSpacing(10);
    m_title = new HubElideLabel("hubDetailTitle", this);
    // As wide as the name, so badges sit right after it; a long name gives way and elides.
    m_title->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    m_titleRow->addWidget(m_title);
    m_titleRow->addStretch(1);
    layout->addLayout(m_titleRow);
    m_meta = new HubElideLabel("hubDetailMeta", this);
    m_meta->hide();
    layout->addWidget(m_meta);
    m_band = new QVBoxLayout;
    m_band->setSpacing(10);
    layout->addLayout(m_band);
    m_tabs = new TabWidget(this);
    m_tabs->setObjectName("hubDetailTabs");
    m_tabs->setDocumentMode(true);
    m_tabs->tabBar()->setProperty("underline", true);
    m_tabs->tabBar()->setElideMode(Qt::ElideNone);
    m_tabs->setProperty("fullRule", true);
    layout->addSpacing(4);
    outer->addWidget(m_tabs, 1);
    // A tab opened from further down the page starts at its top, under the tab bar.
    connect(m_tabs, &QTabWidget::currentChanged, m_tabs, [tabs = m_tabs] {
        tabs->updateGeometry();
        QScrollArea *page = nullptr;
        for (auto *widget = tabs->parentWidget(); widget && !page; widget = widget->parentWidget())
            if (auto *area = qobject_cast<QScrollArea *>(widget); area && area->widget() && area->widget()->isAncestorOf(tabs)) page = area;
        if (!page) return;
        const int top = tabs->mapTo(page->widget(), QPoint(0, 0)).y();
        if (page->verticalScrollBar()->value() > top) page->verticalScrollBar()->setValue(top);
    });
}

void HubDetailPage::addAction(QWidget *action) { m_actions->addWidget(action); }

void HubDetailPage::setTitle(const QString &title, const QString &tooltip) {
    m_title->setFullText(title);
    m_title->setFitTip(tooltip);
}

void HubDetailPage::addBadge(QWidget *badge) { m_titleRow->insertWidget(m_titleRow->count() - 1, badge, 0, Qt::AlignVCenter); }

void HubDetailPage::setMeta(const QString &line) {
    m_meta->setFullText(line);
    m_meta->setVisible(!line.isEmpty());
}

QVBoxLayout *HubDetailPage::addTab(const QString &name) {
    auto *page = new TabPage(m_tabs);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(24, 18, 24, 0);
    layout->setSpacing(18);
    QString title = name;
    m_tabs->addTab(page, title.replace('&', "&&"));
    return layout;
}
