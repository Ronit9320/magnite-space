#pragma once

#include "widgets/sidebarstate.h"

#include <QList>
#include <QPointer>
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
class PanelResizer;

// The left menu: workspace buttons, Recents (the saved chats), the hardware meter and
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
    int expandedWidth() const { return m_state.expandedWidth(); }
    // Applies the state (sliding when animate is true); does not store it. A change is announced.
    void setCollapsed(bool collapsed, bool animate = false);
    // The user's toggle (button or Ctrl+B): flips, slides unless motion is off, and stores the choice.
    void toggle();
    // Turns the chat list's New chat row and the + under Playground off together while a chat is busy.
    void setBusy(bool busy);
    // Verification runs turn the slide off; reduced motion in Settings does too.
    void setAnimationsEnabled(bool enabled) { m_animated = enabled; }

    ChatHistoryList *history() const { return m_history; }
    // The collapse button sits in the title bar; the sidebar keeps its tooltip, name and icon current.
    void bindToggle(QPushButton *toggle);
    ProfileMenu *profile() const { return m_profile; }
    // S4: a count at the right of a workspace's row ("Models 6"); live adds a green dot ("Training ● 1").
    // Zero hides it.
    void setNavCount(int panel, int count, bool live = false);
    // A /training/telemetry reading for the compact meter in the footer.
    void setHardware(const QJsonObject &telemetry);

signals:
    void panelRequested(int panel);
    void collapsedChanged(bool collapsed);
    void expandedWidthChanged(int width);
    void newChatRequested();
    void hardwareRequested();

private:
    QPushButton *makeNavButton(const NavItem &item);
    void applyToggle();
    void applyPresentation();
    void updateExtras();
    void updateCounts();
    void slideTo(int width, bool animate);

    // Sizes: the full menu stays as designed; the collapsed strip gets larger icons and more air.
    static constexpr int kExpandedNavSpacing = 2;
    static constexpr int kCollapsedNavSpacing = 18;
    static constexpr int kExpandedNavHeight = 30;
    static constexpr int kCollapsedNavHeight = 46;
    static constexpr int kExpandedIcon = 18;
    static constexpr int kCollapsedIcon = 24;
    static constexpr int kExpandedNewChat = 30;
    static constexpr int kCollapsedNewChat = 36;
    static constexpr int kNewChatHeight = 34;
    static constexpr int kExpandedPlus = 16;
    static constexpr int kCollapsedPlus = 20;
    static constexpr int kRecentsGap = 18;

    SidebarState m_state;

    int m_chatPanel;
    int m_current = -1;
    QList<QPushButton *> m_buttons;
    ChatHistoryList *m_history = nullptr;
    QPointer<QPushButton> m_toggle;
    QVBoxLayout *m_navigation = nullptr;
    QVBoxLayout *m_layout = nullptr;
    QPushButton *m_newChat = nullptr;
    QLabel *m_newChatKeys = nullptr;
    QPushButton *m_chatButton = nullptr;
    ProfileMenu *m_profile = nullptr;
    QPushButton *m_hardware = nullptr;
    ProgressBar *m_hardwareMeter = nullptr;
    ProgressBar *m_gpuMeter = nullptr;
    QVariantAnimation *m_slide = nullptr;
    PanelResizer *m_resizer = nullptr;
    bool m_animated = true;
    bool m_busy = false;
};
