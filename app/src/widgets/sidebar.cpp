#include "widgets/sidebar.h"
#include "widgets/shortcuts.h"

#include "theme.h"
#include "widgets/appstatusbar.h"
#include "widgets/brandmark.h"
#include "widgets/button.h"
#include "widgets/chathistorylist.h"
#include "widgets/profilemenu.h"
#include "widgets/progressbar.h"
#include "widgets/sidebarstate.h"

#include <QBoxLayout>
#include <QLabel>
#include <QFrame>
#include <QJsonObject>
#include <QPushButton>
#include <QShortcut>
#include <QSpacerItem>
#include <QSettings>
#include <QStyle>
#include <QVariantAnimation>
#include <QVBoxLayout>

Sidebar::Sidebar(const QList<NavItem> &workspaces, int chatPanel, QWidget *parent)
    : QWidget(parent), m_state(SidebarState::load()), m_chatPanel(chatPanel) {
    setObjectName("sidebar");
    setAttribute(Qt::WA_StyledBackground, true);   // a QWidget subclass needs this for the QSS background
    setFixedWidth(SidebarState::kExpandedWidth);

    auto *layout = new QVBoxLayout(this);
    m_layout = layout;
    layout->setContentsMargins(14, 20, 14, 16);
    layout->setSpacing(6);
    auto *brand = new QVBoxLayout();
    layout->addLayout(brand);

    // The logo and the collapse button share one row when expanded and stack when collapsed.
    m_top = new QBoxLayout(QBoxLayout::LeftToRight);
    m_top->setSpacing(6);
    brand->addLayout(m_top);
    m_seal = new BrandSymbol(this);
    m_seal->setFixedSize(30, 30);
    const QString brandTooltip = "Magnite Space · Intelligence on your own terms";
    m_seal->setToolTip(brandTooltip);
    m_toggle = new QPushButton(this);
    m_toggle->setObjectName("sidebarToggle");
    m_toggle->setFixedSize(24, 28);   // a usable hit area that still fits beside the 158px wordmark
    m_toggle->setCursor(Qt::PointingHandCursor);
    connect(m_toggle, &QPushButton::clicked, this, &Sidebar::toggle);
    m_top->addWidget(m_seal);
    // Expanded, this pushes the toggle to the right edge; collapsed (stacked) it must not take height.
    m_topGap = new QSpacerItem(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_top->addSpacerItem(m_topGap);
    m_top->addWidget(m_toggle, 0, Qt::AlignTop);
    m_wordmark = new BrandLockup(158, this);
    m_wordmark->setObjectName("logoLabel");
    m_wordmark->setFixedHeight(35);
    m_wordmark->setToolTip(brandTooltip);
    m_top->insertWidget(1,m_wordmark);

    m_gap = new QSpacerItem(0, 24, QSizePolicy::Minimum, QSizePolicy::Fixed);
    layout->addSpacerItem(m_gap);
    auto *navigation = new QVBoxLayout();
    m_navigation = navigation;
    navigation->setSpacing(kExpandedNavSpacing);
    layout->addLayout(navigation, 1);

    for (const NavItem &item : workspaces) {
        auto *button = makeNavButton(item);
        navigation->addWidget(button);
        if (item.panel == m_chatPanel) m_chatButton = button;
    }
    // A hairline between the workspaces and Recents, kept in the collapsed strip too.
    auto *divider = new QFrame(this);
    divider->setObjectName("sidebarDivider");
    divider->setFixedHeight(1);
    navigation->addSpacing(kDividerGap);
    navigation->addWidget(divider);
    navigation->addSpacing(kDividerGap);
    // Collapsed, a small + stands in for Recents' New chat row.
    m_newChat = new Button(this);
    m_newChat->setObjectName("sidebarNewChat");
    m_newChat->setFlat(true);   // an icon like the workspace items: no box until hovered
    m_newChat->setProperty("quietFocus", true);
    m_newChat->setFixedSize(kExpandedNewChat, kExpandedNewChat);
    m_newChat->setToolTip("New chat");
    m_newChat->setAccessibleName("New chat");
    m_newChat->setCursor(Qt::PointingHandCursor);
    connect(m_newChat, &QPushButton::clicked, this, &Sidebar::newChatRequested);
    navigation->addWidget(m_newChat, 0, Qt::AlignHCenter);
    m_history = new ChatHistoryList(this);
    m_history->useConversationWorkspace();
    navigation->addWidget(m_history, 1);
    navigation->addStretch();   // collapsed, the hidden list leaves its height here so the icons stay at the top
    // The + turns accent while a new, unsaved conversation is the open one.
    connect(m_history, &ChatHistoryList::openChanged, this, &Sidebar::refreshIcons);

    // Footer: this computer's GPU (or CPU) and memory at a glance, then the profile menu.
    m_hardware = new Button(this);
    m_hardware->setObjectName("sidebarHardware");
    m_hardware->setFlat(true);
    m_hardware->setProperty("leftAligned", true);
    m_hardware->setCursor(Qt::PointingHandCursor);
    m_hardware->setFixedHeight(40);
    connect(m_hardware, &QPushButton::clicked, this, &Sidebar::hardwareRequested);
    auto *hardwareBody = new QVBoxLayout(m_hardware);
    hardwareBody->setContentsMargins(8, 4, 8, 6);
    hardwareBody->setSpacing(4);
    auto *hardwareText = new QLabel(m_hardware);
    hardwareText->setObjectName("sidebarHardwareText");
    hardwareText->setAttribute(Qt::WA_TransparentForMouseEvents);
    hardwareText->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    hardwareBody->addWidget(hardwareText);
    m_hardwareMeter = new ProgressBar(m_hardware);
    m_hardwareMeter->setObjectName("sidebarHardwareMeter");
    m_hardwareMeter->setTextVisible(false);
    m_hardwareMeter->setFixedHeight(4);
    m_hardwareMeter->setRange(0, 100);
    m_hardwareMeter->setAttribute(Qt::WA_TransparentForMouseEvents);
    hardwareBody->addWidget(m_hardwareMeter);
    m_profile = new ProfileMenu(this);
    auto *footer = new QVBoxLayout;
    footer->setSpacing(4);
    footer->addWidget(m_hardware);
    footer->addWidget(m_profile);
    layout->addLayout(footer);
    setHardware(QJsonObject{});

    auto *collapseKey = new QShortcut(Shortcuts::collapseSidebar(), this);
    collapseKey->setContext(Qt::WindowShortcut);
    connect(collapseKey, &QShortcut::activated, this, &Sidebar::toggle);
    m_slide = new QVariantAnimation(this);
    m_slide->setDuration(180);
    m_slide->setEasingCurve(QEasingCurve::InOutCubic);
    connect(m_slide, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) { setFixedWidth(value.toInt()); });
    connect(m_slide, &QVariantAnimation::finished, this, [this]() {
        applyPresentation();   // an expanding sidebar shows its text only once it is wide enough
        setFixedWidth(m_state.width());
    });
    applyToggle();
    applyPresentation();
    setFixedWidth(m_state.width());   // a stored collapsed choice shows from the very first paint
}

QPushButton *Sidebar::makeNavButton(const NavItem &item) {
    auto *button = new QPushButton(item.label);
    button->setObjectName("navBtn");
    button->setCheckable(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setProperty("navicon", item.icon);
    button->setProperty("panel", item.panel);
    button->setProperty("label", item.label);
    connect(button, &QPushButton::clicked, this, [this, item]() { emit panelRequested(item.panel); });
    button->setMinimumHeight(kExpandedNavHeight);
    if (item.panel <= 8) {   // Ctrl+1…Ctrl+9
        auto *shortcut = new QShortcut(Shortcuts::workspace(item.panel), this);
        connect(shortcut, &QShortcut::activated, button, &QPushButton::click);
    }
    m_buttons.append(button);
    return button;
}

void Sidebar::setCurrentPanel(int panel) {
    m_current = panel;
    for (auto *button : m_buttons)
        button->setChecked(button->property("panel").toInt() == panel);
    updateExtras();
    refreshIcons();
}

void Sidebar::setCollapsed(bool collapsed, bool animate) {
    if (m_state.collapsed() == collapsed) return;
    // Focus inside a list that is about to disappear moves to the Chat button.
    // (window()->focusWidget() is where focus really is; this widget's own focusWidget() can be a stale memory.)
    QWidget *focused = window()->focusWidget();
    if (collapsed && m_history && focused && m_history->isAncestorOf(focused))
        (m_chatButton ? m_chatButton : m_toggle)->setFocus();
    m_state.setCollapsed(collapsed);
    applyToggle();
    if (!animate) {
        m_slide->stop();
        applyPresentation();
        setFixedWidth(m_state.width());
    } else {
        if (collapsed) applyPresentation();   // a collapsing sidebar drops its text at the start of the slide
        slideTo(m_state.width(), true);
    }
    emit collapsedChanged(collapsed);
}

void Sidebar::toggle() {
    const bool reduced = QSettings().value("appearance/studio3ReducedMotion", false).toBool();
    setCollapsed(!m_state.collapsed(), m_animated && !reduced);
    m_state.save();
}

void Sidebar::setBusy(bool busy) {
    m_busy = busy;
    if (m_history) m_history->setBusy(busy);
    if (m_newChat) m_newChat->setEnabled(!busy);
    refreshIcons();
}

void Sidebar::slideTo(int width, bool animate) {
    m_slide->stop();
    if (!animate || width == this->width()) {
        setFixedWidth(width);
        applyPresentation();   // no slide will run, so nothing else will finish the change
        return;
    }
    m_slide->setStartValue(this->width());
    m_slide->setEndValue(width);
    m_slide->start();
}

void Sidebar::applyToggle() {
    m_toggle->setToolTip(m_state.collapsed() ? tr("Expand sidebar") : m_state.toggleTooltip());
    m_toggle->setAccessibleName(m_state.collapsed() ? "Expand sidebar" : "Collapse sidebar");
    m_toggle->setIcon(Theme::coloredIcon(m_state.collapsed() ? "chevron-right" : "chevron-left", QColor(Theme::textSecondary()), 14));
    m_toggle->setIconSize(QSize(14, 14));
}

void Sidebar::updateExtras() {
    // Recents shows under the workspaces whichever one is open; collapsed, the + stands in for it.
    if (m_history) m_history->setVisible(m_state.showHistory(true));
    if (m_newChat) m_newChat->setVisible(m_state.showNewChatButton(true));
}

void Sidebar::setHardware(const QJsonObject &telemetry) {
    const QString text = AppStatusBar::hardwareText(telemetry);
    const double used = telemetry["used_bytes"].toDouble(-1), total = telemetry["total_bytes"].toDouble(-1);
    m_hardware->findChild<QLabel *>("sidebarHardwareText")->setText(text);
    // Memory in use is a real share of the total, so it is a determinate bar.
    m_hardwareMeter->setValue(used >= 0 && total > 0 ? qBound(0, qRound(used * 100 / total), 100) : 0);
    m_hardwareMeter->setVisible(used >= 0 && total > 0);
    const QString detail = telemetry["device"].toString();
    m_hardware->setToolTip((detail.isEmpty() ? text : detail + " · " + text) + "\nShow hardware details");
    m_hardware->setAccessibleName(text + ", show hardware details");
}

void Sidebar::applyPresentation() {
    const bool collapsed = m_state.collapsed();
    setProperty("collapsed", collapsed);
    m_layout->setContentsMargins(collapsed ? 8 : 14, collapsed ? 16 : 20, collapsed ? 8 : 14, collapsed ? 16 : 16);
    m_navigation->setSpacing(collapsed ? kCollapsedNavSpacing : kExpandedNavSpacing);
    m_top->setSpacing(collapsed ? 14 : 6);
    m_gap->changeSize(0, collapsed ? 20 : 24, QSizePolicy::Minimum, QSizePolicy::Fixed);
    m_top->setDirection(collapsed ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    if (collapsed) m_topGap->changeSize(0, 6, QSizePolicy::Minimum, QSizePolicy::Fixed);
    else m_topGap->changeSize(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_top->setAlignment(m_seal, collapsed ? Qt::AlignHCenter : Qt::Alignment());
    m_top->setAlignment(m_toggle, collapsed ? Qt::AlignHCenter : Qt::AlignTop);
    m_seal->setVisible(collapsed);
    m_wordmark->setVisible(m_state.showLabels());
    m_hardware->setVisible(m_state.showLabels());
    m_profile->setCompact(collapsed);
    for (auto *button : m_buttons) {
        const QString label = button->property("label").toString();
        button->setText(m_state.showLabels() ? label : QString());
        button->setAccessibleName(label);
        const int panel = button->property("panel").toInt();
        button->setToolTip(collapsed || panel > 8 ? label : label + " · " + Shortcuts::label(Shortcuts::workspace(panel)));
        button->setMinimumHeight(collapsed ? kCollapsedNavHeight : kExpandedNavHeight);
    }
    if (m_newChat) {
        const int side = collapsed ? kCollapsedNewChat : kExpandedNewChat;
        m_newChat->setFixedSize(side, side);
    }
    updateExtras();
    // Dynamic-property rules (QWidget#sidebar[collapsed="true"] ...) apply to the children too.
    style()->unpolish(this);
    style()->polish(this);
    for (auto *child : findChildren<QWidget *>()) {
        style()->unpolish(child);
        style()->polish(child);
    }
    m_layout->invalidate();
    refreshIcons();
}

void Sidebar::refreshIcons() {
    // Stroke-tinted icons: accent on the open workspace, secondary when idle.
    for (auto *button : m_buttons) {
        const QString name = button->property("navicon").toString();
        const QColor color = button->isChecked() ? QColor(Theme::accentPrimary()) : QColor(Theme::textSecondary());
        const int icon = m_state.collapsed() ? kCollapsedIcon : kExpandedIcon;
        button->setIcon(Theme::coloredIcon(name, color, icon));
        button->setIconSize(QSize(icon, icon));
    }
    applyToggle();
    if (m_newChat) {
        const int plus = m_state.collapsed() ? kCollapsedPlus : kExpandedPlus;
        // Tinted like the workspace icons: secondary when idle, accent while a new conversation is open.
        const bool selected = m_current == m_chatPanel && m_history && !m_history->hasOpenChat();
        const QColor tone(!m_newChat->isEnabled() ? Theme::textMuted() : selected ? Theme::accentPrimary() : Theme::textSecondary());
        m_newChat->setProperty("selected", selected);
        m_newChat->setIcon(Theme::coloredIcon("plus", tone, plus));
        m_newChat->setIconSize(QSize(plus, plus));
    }
    if (m_history) m_history->refreshIcons();
}
