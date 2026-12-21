#include "panels/modelsworkspace.h"
#include "widgets/tabwidget.h"
#include "widgets/uikit.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QStackedWidget>
#include <QVBoxLayout>

ModelsWorkspace::ModelsWorkspace(QWidget *library, QWidget *discover, QWidget *downloads, QWidget *parent)
    : QWidget(parent), m_tabs(new SegmentedTabBar(this)), m_pages(new QStackedWidget(this)), m_actions(new QStackedWidget(this)) {
    setObjectName("modelsWorkspace");
    m_tabs->setObjectName("modelsTabs");
    m_tabs->setProperty("outlined", true);
    m_tabs->setExpanding(false);
    m_tabs->setDrawBase(false);
    for (const char *label : {"Library", "Discover", "Downloads"}) m_tabs->addTab(tr(label));
    m_tabs->setAccessibleName(tr("Models"));
    for (auto *page : {library, discover, downloads}) m_pages->addWidget(page);
    // One slot per tab; a tab without an action keeps an empty slot.
    m_actions->setObjectName("modelsHeaderActions");
    for (int i = 0; i < 3; ++i) {
        auto *slot = new QWidget(m_actions);
        auto *slotLayout = new QHBoxLayout(slot);
        slotLayout->setContentsMargins(0, 0, 0, 0);
        slotLayout->setSpacing(8);
        slotLayout->addStretch(1);
        m_actions->addWidget(slot);
    }
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto *header = new QWidget(this);
    header->setObjectName("modelsHeader");
    auto *bar = new QHBoxLayout(header);
    bar->setContentsMargins(24, 10, 24, 10);
    bar->setSpacing(14);
    auto *title = new QLabel(tr("Models"), header);
    title->setObjectName("modelsTitle");
    bar->addWidget(title);
    bar->addWidget(m_tabs);
    bar->addStretch(1);
    bar->addWidget(m_actions);
    root->addWidget(header);
    root->addWidget(UiKit::hairline(Qt::Horizontal, this));
    root->addWidget(m_pages, 1);
    connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) {
        if (index < 0) return;
        m_pages->setCurrentIndex(index);
        m_actions->setCurrentIndex(index);
        emit currentTabChanged(ModelsTab(index));
    });
}

ModelsTab ModelsWorkspace::currentTab() const { return ModelsTab(m_pages->currentIndex()); }

void ModelsWorkspace::setCurrentTab(ModelsTab tab) {
    m_tabs->setCurrentIndex(int(tab));
    m_pages->setCurrentIndex(int(tab));
    m_actions->setCurrentIndex(int(tab));
}

void ModelsWorkspace::setDownloadCount(int count) {
    m_tabs->setTabBadge(int(ModelsTab::Downloads), count > 0 ? QString::number(count) : QString());
}

void ModelsWorkspace::setHeaderAction(ModelsTab tab, QWidget *action) {
    if (!action) return;
    auto *slot = m_actions->widget(int(tab));
    // A page's action keeps the visibility the page gave it; a new, unparented one is shown.
    const bool shown = !action->parentWidget() || !action->isHidden();
    action->setParent(slot);
    static_cast<QHBoxLayout *>(slot->layout())->addWidget(action);
    action->setVisible(shown);
}
