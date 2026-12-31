#include "panels/modelsworkspace.h"
#include "theme.h"
#include "widgets/button.h"
#include "widgets/tabwidget.h"
#include "widgets/uikit.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QStackedWidget>
#include <QVBoxLayout>

ModelsWorkspace::ModelsWorkspace(QWidget *library, QWidget *discover, QWidget *parent)
    : QWidget(parent), m_tabs(new SegmentedTabBar(this)), m_pages(new QStackedWidget(this)), m_actions(new QStackedWidget(this)) {
    setObjectName("modelsWorkspace");
    m_tabs->setObjectName("modelsTabs");
    m_tabs->setExpanding(false);
    m_tabs->setDrawBase(false);
    for (const char *label : {"Library", "Discover"}) m_tabs->addTab(tr(label));
    m_tabs->setAccessibleName(tr("Models"));
    for (auto *page : {library, discover}) m_pages->addWidget(page);
    // One slot per tab; a tab without an action keeps an empty slot.
    m_actions->setObjectName("modelsHeaderActions");
    for (int i = 0; i < m_tabs->count(); ++i) {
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
    m_downloads = new Button(header);
    m_downloads->setObjectName("modelsDownloads");
    m_downloads->setProperty("themeIcon", "download");
    setDownloadCount(0);
    connect(m_downloads, &QPushButton::clicked, this, &ModelsWorkspace::downloadsRequested);
    bar->addWidget(m_downloads);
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
    // The icon turns orange with the count, so a running download shows on either tab.
    const bool active = count > 0;
    m_downloads->setText(active ? tr("Downloads · %1").arg(count) : tr("Downloads"));
    m_downloads->setAccessibleName(active ? tr("Downloads, %1 in progress").arg(count) : tr("Downloads"));
    m_downloads->setToolTip(tr("Downloads in progress and download history"));
    m_downloads->setProperty("themeIconTone", active ? QVariant("accent") : QVariant());
    m_downloads->setIcon(Theme::coloredIcon("download", QColor(active ? Theme::accentPrimary() : Theme::textSecondary()), 16));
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
