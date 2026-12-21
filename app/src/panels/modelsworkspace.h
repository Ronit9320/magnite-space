#pragma once
#include <QWidget>

class QLabel;
class QStackedWidget;
class SegmentedTabBar;

enum class ModelsTab { Library, Discover, Downloads };

// The Models workspace: one header row ("Models", the Library | Discover | Downloads switch, the open
// tab's action on the right, a divider under it) over the Library, Discover (the model hub) and
// Downloads pages. The pages keep their own panels and backend calls; this only switches between them.
class ModelsWorkspace : public QWidget {
    Q_OBJECT
public:
    ModelsWorkspace(QWidget *library, QWidget *discover, QWidget *downloads, QWidget *parent = nullptr);
    ModelsTab currentTab() const;
    void setCurrentTab(ModelsTab tab);
    // An orange count on the Downloads tab while downloads run or wait; 0 hides it.
    void setDownloadCount(int count);
    // The tab's own action, shown at the right of the header while that tab is open (Library's
    // Import…, Downloads' Clear history). The page keeps deciding when it is visible or enabled.
    void setHeaderAction(ModelsTab tab, QWidget *action);

signals:
    void currentTabChanged(ModelsTab tab);

private:
    SegmentedTabBar *m_tabs;
    QStackedWidget *m_pages;
    QStackedWidget *m_actions;
};
