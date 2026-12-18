#pragma once
#include "widgets/button.h"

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

private:
    QLabel *m_avatar;
    QLabel *m_name;
    QLabel *m_subtitle;
    QMenu *m_menu;
};
