#pragma once
#include <QWidget>

class QLabel;
class QPushButton;
class QStackedWidget;
class SegmentedTabBar;

enum class ModelsTab { Library, Discover };

// The Models workspace: one header row ("Models", the Library | Discover switch, the open tab's action
// and the Downloads button on the right, a divider under it) over the Library and Discover (the model
// hub) pages. The pages keep their own panels and backend calls; this only switches between them.
class ModelsWorkspace : public QWidget {
    Q_OBJECT
public:
    ModelsWorkspace(QWidget *library, QWidget *discover, QWidget *parent = nullptr);
    ModelsTab currentTab() const;
    void setCurrentTab(ModelsTab tab);
    // The Downloads button's count while downloads run or wait; 0 hides it.
    void setDownloadCount(int count);
    // The tab's own action, shown at the right of the header while that tab is open (Library's
    // Import…). The page keeps deciding when it is visible or enabled.
    void setHeaderAction(ModelsTab tab, QWidget *action);

signals:
    void currentTabChanged(ModelsTab tab);
    void downloadsRequested();   // the Downloads button: what is downloading, and the history

private:
    SegmentedTabBar *m_tabs;
    QStackedWidget *m_pages;
    QStackedWidget *m_actions;
    QPushButton *m_downloads;
};
