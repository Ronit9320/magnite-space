#pragma once
#include <QWidget>

class QStackedWidget;
class SegmentedTabBar;

enum class ModelsTab { Library, Discover, Downloads };

// The Models workspace: one tab bar over the Library, Discover (the model hub) and Downloads pages.
// The pages keep their own panels and backend calls; this only switches between them.
class ModelsWorkspace : public QWidget {
    Q_OBJECT
public:
    ModelsWorkspace(QWidget *library, QWidget *discover, QWidget *downloads, QWidget *parent = nullptr);
    ModelsTab currentTab() const;
    void setCurrentTab(ModelsTab tab);
    // Shown on the Downloads tab while downloads run or wait ("Downloads · 2"); 0 clears it.
    void setDownloadCount(int count);

signals:
    void currentTabChanged(ModelsTab tab);

private:
    SegmentedTabBar *m_tabs;
    QStackedWidget *m_pages;
};
