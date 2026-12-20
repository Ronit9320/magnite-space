#pragma once
#include "widgets/button.h"

class QAction;
class QLabel;
class QMenu;

// The sidebar footer: the profile name over "Settings and help". It opens a menu with Settings,
// Theme, Keyboard shortcuts, Help and docs, What's new, Check for updates and About. Collapsed,
// only the round avatar (the name's first letter) shows.
class ProfileMenu : public Button {
    Q_OBJECT
public:
    explicit ProfileMenu(QWidget *parent = nullptr);
    void setProfileName(const QString &name);   // empty shows "Profile"
    QString profileName() const;
    void setCompact(bool compact);
    // The data folder named in the menu's header ("Local profile · ~/.magnite"); home is shortened to ~.
    void setDataDirectory(const QString &path);
    QMenu *menu() const { return m_menu; }
    void openMenu();

signals:
    void settingsRequested();
    void themeRequested(const QString &mode);   // "light", "dark" or "system"
    void shortcutsRequested();
    void helpRequested();
    void whatsNewRequested();
    void updatesRequested();
    void aboutRequested();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void refreshIcon();
    QLabel *m_avatar;
    QLabel *m_name;
    QLabel *m_subtitle;
    QLabel *m_chevrons;
    QMenu *m_menu;
    QMenu *m_theme = nullptr;
    QLabel *m_menuName = nullptr;
    QLabel *m_menuDetail = nullptr;
    QAction *m_settings = nullptr, *m_shortcuts = nullptr, *m_help = nullptr, *m_whatsNew = nullptr,
            *m_updates = nullptr, *m_about = nullptr;
};
