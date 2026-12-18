#pragma once

#include "widgets/sidebarstate.h"

#include <QList>
#include <QString>
#include <QWidget>

class ChatHistoryList;
class ProfileMenu;
class ProgressBar;
class QJsonObject;
class QBoxLayout;
class QLabel;
class QPushButton;
class QSpacerItem;
class QVariantAnimation;
class QVBoxLayout;

// The left menu: brand block, workspace buttons, Recents (the saved chats), the hardware meter and
// the profile menu. It only asks (signals); the main window switches panels.
class Sidebar : public QWidget {
    Q_OBJECT

public:
    struct NavItem {
        QString label;
        QString icon;
        int panel;
    };

    // Workspaces in order; chatPanel is the workspace that opens a chat (focus lands on its button when
    // the chat list hides). Ctrl+(panel+1) is a shortcut for every item up to Ctrl+9.
    Sidebar(const QList<NavItem> &workspaces, int chatPanel, QWidget *parent = nullptr);

    // Checks that panel's button.
    void setCurrentPanel(int panel);
    // Re-tints the nav icons and the chat list's icons for the current theme.
    void refreshIcons();

    bool isCollapsed() const { return m_state.collapsed(); }
    // Applies the state (sliding when animate is true); does not store it. A change is announced.
    void setCollapsed(bool collapsed, bool animate = false);
    // The user's toggle (button or Ctrl+B): flips, slides unless motion is off, and stores the choice.
    void toggle();
    // Turns the chat list's New chat row and the + under Playground off together while a chat is busy.
    void setBusy(bool busy);
    // Verification runs turn the slide off; reduced motion in Settings does too.
    void setAnimationsEnabled(bool enabled) { m_animated = enabled; }

    ChatHistoryList *history() const { return m_history; }
    QWidget *brandSeal() const { return m_seal; }
    ProfileMenu *profile() const { return m_profile; }
    // A /training/telemetry reading for the compact meter in the footer.
    void setHardware(const QJsonObject &telemetry);

signals:
    void panelRequested(int panel);
    void collapsedChanged(bool collapsed);
    void newChatRequested();
    void hardwareRequested();

private:
    QPushButton *makeNavButton(const NavItem &item);
    void applyToggle();
    void applyPresentation();
    void updateExtras();
    void slideTo(int width, bool animate);

    // Sizes: the full menu stays as designed; the collapsed strip gets larger icons and more air.
    static constexpr int kExpandedNavSpacing = 8;
    static constexpr int kCollapsedNavSpacing = 18;
    static constexpr int kExpandedNavHeight = 42;
    static constexpr int kCollapsedNavHeight = 46;
    static constexpr int kExpandedIcon = 18;
    static constexpr int kCollapsedIcon = 24;
    static constexpr int kExpandedNewChat = 30;
    static constexpr int kCollapsedNewChat = 36;
    static constexpr int kExpandedPlus = 14;
    static constexpr int kCollapsedPlus = 20;
    static constexpr int kDividerGap = 4;

    SidebarState m_state;

    int m_chatPanel;
    int m_current = -1;
    QList<QPushButton *> m_buttons;
    ChatHistoryList *m_history = nullptr;
    QWidget *m_seal = nullptr;
    QPushButton *m_toggle = nullptr;
    QWidget *m_wordmark = nullptr;
    QVBoxLayout *m_navigation = nullptr;
    QVBoxLayout *m_layout = nullptr;
    QBoxLayout *m_top = nullptr;
    QSpacerItem *m_gap = nullptr;
    QSpacerItem *m_topGap = nullptr;
    QPushButton *m_newChat = nullptr;
    QPushButton *m_chatButton = nullptr;
    ProfileMenu *m_profile = nullptr;
    QPushButton *m_hardware = nullptr;
    ProgressBar *m_hardwareMeter = nullptr;
    QVariantAnimation *m_slide = nullptr;
    bool m_animated = true;
    bool m_busy = false;
};
