#include "panels/modelsworkspace.h"
#include "widgets/tabwidget.h"

#include <QHBoxLayout>
#include <QStackedWidget>
#include <QVBoxLayout>

ModelsWorkspace::ModelsWorkspace(QWidget *library, QWidget *discover, QWidget *downloads, QWidget *parent)
    : QWidget(parent), m_tabs(new SegmentedTabBar(this)), m_pages(new QStackedWidget(this)) {
    setObjectName("modelsWorkspace");
    m_tabs->setObjectName("modelsTabs");
    m_tabs->setExpanding(false);
    m_tabs->setDrawBase(false);
    for (const char *label : {"Library", "Discover", "Downloads"}) m_tabs->addTab(tr(label));
    m_tabs->setAccessibleName(tr("Models"));
    for (auto *page : {library, discover, downloads}) m_pages->addWidget(page);
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(32, 14, 32, 0);
    bar->addWidget(m_tabs);
    bar->addStretch(1);
    root->addLayout(bar);
    root->addWidget(m_pages, 1);
    connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) {
        if (index < 0) return;
        m_pages->setCurrentIndex(index);
        emit currentTabChanged(ModelsTab(index));
    });
}

ModelsTab ModelsWorkspace::currentTab() const { return ModelsTab(m_pages->currentIndex()); }

void ModelsWorkspace::setCurrentTab(ModelsTab tab) {
    m_tabs->setCurrentIndex(int(tab));
    m_pages->setCurrentIndex(int(tab));
}

void ModelsWorkspace::setDownloadCount(int count) {
    m_tabs->setTabText(int(ModelsTab::Downloads), count > 0 ? tr("Downloads · %1").arg(count) : tr("Downloads"));
}
