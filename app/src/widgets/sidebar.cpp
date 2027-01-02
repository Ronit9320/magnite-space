#include "widgets/panelresizer.h"
#include "widgets/sidebar.h"
#include "widgets/shortcuts.h"

#include "theme.h"
#include "widgets/appstatusbar.h"
#include "widgets/button.h"
#include "widgets/chathistorylist.h"
#include "widgets/profilemenu.h"
#include "widgets/progressbar.h"
#include "widgets/sidebarstate.h"
#include "widgets/uikit.h"
#include "textformat.h"

#include <QBoxLayout>
#include <QLabel>
#include <QGridLayout>
#include <QPainter>
#include <QHBoxLayout>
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
    layout->setContentsMargins(14, 12, 14, 16);
    layout->setSpacing(6);
    // S1: New chat leads the menu, an accent button with its shortcut drawn as a key.
    m_newChat = new Button(this);
    m_newChat->setObjectName("sidebarNewChat");
    m_newChat->setProperty("primary", true);
    m_newChat->setProperty("leftAligned", true);
    m_newChat->setText("New chat");
    m_newChat->setAccessibleName("New chat");
    m_newChat->setToolTip("New chat · " + Shortcuts::label(Shortcuts::newChat()));
    m_newChat->setCursor(Qt::PointingHandCursor);
    m_newChat->setFixedHeight(kNewChatHeight);
    // A fixed row: Button's height-for-width would size it to its text and squeeze it in the column.
    m_newChat->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    {
        auto *row = new QHBoxLayout(m_newChat);
        row->setContentsMargins(0, 0, 8, 0);
        row->addStretch(1);
        m_newChatKeys = UiKit::keycap(Shortcuts::label(Shortcuts::newChat()).replace('+', ' '), m_newChat);
        m_newChatKeys->setProperty("onAccent", true);
        m_newChatKeys->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(m_newChatKeys);
    }
    connect(m_newChat, &QPushButton::clicked, this, &Sidebar::newChatRequested);
    layout->addWidget(m_newChat);
    layout->addSpacing(6);

    auto *navigation = new QVBoxLayout();
    m_navigation = navigation;
    navigation->setSpacing(kExpandedNavSpacing);
    layout->addLayout(navigation, 1);

    for (const NavItem &item : workspaces) {
        auto *button = makeNavButton(item);
        navigation->addWidget(button);
        if (item.panel == m_chatPanel) m_chatButton = button;
    }
    // Recents follows the workspaces with air but no divider (S6).
    navigation->addSpacing(kRecentsGap);
    m_history = new ChatHistoryList(this);
    m_history->useConversationWorkspace();
    navigation->addWidget(m_history, 1);
    navigation->addStretch();   // collapsed, the hidden list leaves its height here so the icons stay at the top
    // A different chat opening re-tints the list.
    connect(m_history, &ChatHistoryList::openChanged, this, &Sidebar::refreshIcons);

    // Footer (S9): a card with this computer's GPU and its temperature, then GPU use and memory
    // as two small meters with mono readings; then the profile menu.
    m_hardware = new Button(this);
    m_hardware->setObjectName("sidebarHardware");
    m_hardware->setProperty("sidebarCard", true);
    m_hardware->setCursor(Qt::PointingHandCursor);
    m_hardware->setFixedHeight(76);
    m_hardware->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);   // no height-for-width (see New chat)
    connect(m_hardware, &QPushButton::clicked, this, &Sidebar::hardwareRequested);
    auto *hardwareBody = new QGridLayout(m_hardware);
    hardwareBody->setContentsMargins(12, 8, 12, 8);
    hardwareBody->setHorizontalSpacing(8);
    hardwareBody->setVerticalSpacing(5);
    const auto part = [this](const char *name) {
        auto *label = new QLabel(m_hardware);
        label->setObjectName(name);
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        return label;
    };
    auto *device = part("sidebarHardwareDevice");
    device->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *temperature = part("sidebarHardwareTemp");
    temperature->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    hardwareBody->addWidget(device, 0, 0, 1, 2);
    hardwareBody->addWidget(temperature, 0, 2);
    const auto meterRow = [&](int row, const char *caption, const char *barName, const char *valueName, ProgressBar **bar) {
        auto *label = part("sidebarMeterLabel");
        label->setText(caption);
        *bar = new ProgressBar(m_hardware);
        (*bar)->setObjectName(barName);
        (*bar)->setTextVisible(false);
        (*bar)->setFixedHeight(4);
        (*bar)->setRange(0, 100);
        (*bar)->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *value = part(valueName);
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        value->setMinimumWidth(34);
        hardwareBody->addWidget(label, row, 0);
        hardwareBody->addWidget(*bar, row, 1, Qt::AlignVCenter);
        hardwareBody->addWidget(value, row, 2);
    };
    meterRow(1, "GPU", "sidebarGpuMeter", "sidebarGpuValue", &m_gpuMeter);
    meterRow(2, "VRAM", "sidebarHardwareMeter", "sidebarMemoryValue", &m_hardwareMeter);
    hardwareBody->setColumnStretch(1, 1);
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
        m_resizer->setActive(!m_state.collapsed());
    });
    m_resizer = new PanelResizer(this, Qt::RightEdge, QStringLiteral("sidebar"), {SidebarState::kExpandedWidth, 190, 380, 620});
    m_state.setExpandedWidth(m_resizer->panelWidth());
    m_resizer->onChanged([this](int width) {
        m_state.setExpandedWidth(width);
        emit expandedWidthChanged(width);
    });
    m_resizer->setActive(!m_state.collapsed());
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
    connect(button, &QPushButton::clicked, this, [this, item]() {
        emit panelRequested(item.panel);
        setCurrentPanel(m_current);   // the click flipped the button itself; what is on screen decides
    });
    button->setFixedHeight(kExpandedNavHeight);
    {   // S4: a count at the right edge (Models 6), with a green dot while something runs (Training ● 1).
        auto *row = new QHBoxLayout(button);
        row->setContentsMargins(0, 0, 10, 0);
        row->setSpacing(6);
        row->addStretch(1);
        auto *dot = new QLabel(button);
        dot->setObjectName("navLiveDot");
        dot->setFixedSize(6, 6);
        dot->hide();
        auto *count = new QLabel(button);
        count->setObjectName("navCount");
        count->hide();
        for (auto *label : {dot, count}) { label->setAttribute(Qt::WA_TransparentForMouseEvents); row->addWidget(label, 0, Qt::AlignVCenter); }
    }
    if (item.panel <= 8) {   // Ctrl+1…Ctrl+9
        auto *shortcut = new QShortcut(Shortcuts::workspace(item.panel), this);
        connect(shortcut, &QShortcut::activated, button, &QPushButton::click);
    }
    m_buttons.append(button);
    return button;
}

void Sidebar::setNavCount(int panel, int count, bool live) {
    for (auto *button : m_buttons) {
        if (button->property("panel").toInt() != panel) continue;
        button->setProperty("navCount", count);
        button->setProperty("navLive", live);
    }
    updateCounts();
}

void Sidebar::updateCounts() {
    for (auto *button : m_buttons) {
        const int count = button->property("navCount").toInt();
        const bool live = button->property("navLive").toBool();
        const bool shown = m_state.showLabels() && count > 0;
        auto *label = button->findChild<QLabel *>("navCount");
        label->setText(QString::number(count));
        label->setVisible(shown);
        button->findChild<QLabel *>("navLiveDot")->setVisible(shown && live);
        const QString label0 = button->property("label").toString();
        button->setAccessibleName(count > 0 ? QString("%1, %2%3").arg(label0).arg(count).arg(live ? " running" : "") : label0);
    }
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
        if (m_chatButton) m_chatButton->setFocus();
    m_state.setCollapsed(collapsed);
    m_resizer->setActive(false);   // it has its width back once the menu is open and still
    applyToggle();
    if (!animate) {
        m_slide->stop();
        applyPresentation();
        setFixedWidth(m_state.width());
        m_resizer->setActive(!collapsed);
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
        m_resizer->setActive(!m_state.collapsed());
        return;
    }
    m_slide->setStartValue(this->width());
    m_slide->setEndValue(width);
    m_slide->start();
}

void Sidebar::bindToggle(QPushButton *toggle) {
    m_toggle = toggle;
    connect(toggle, &QPushButton::clicked, this, &Sidebar::toggle);
    applyToggle();
}

void Sidebar::applyToggle() {
    // The toggle lives in the title bar; it names what a click will do.
    if (!m_toggle) return;
    m_toggle->setToolTip(m_state.collapsed() ? tr("Expand sidebar") : m_state.toggleTooltip());
    m_toggle->setAccessibleName(m_state.collapsed() ? "Expand sidebar" : "Collapse sidebar");
    m_toggle->setIcon(Theme::coloredIcon("panel-left", QColor(Theme::textSecondary()), 18));
    m_toggle->setIconSize(QSize(18, 18));
}

void Sidebar::updateExtras() {
    // Recents shows under the workspaces whichever one is open; collapsed, the + stands in for it.
    if (m_history) m_history->setVisible(m_state.showHistory(true));
}

void Sidebar::setHardware(const QJsonObject &telemetry) {
    const QString text = AppStatusBar::hardwareText(telemetry);
    const auto label = [this](const char *name) { return m_hardware->findChild<QLabel *>(name); };
    const bool cpu = !telemetry["utilization_percent"].isDouble() && telemetry["cpu_percent"].isDouble();
    const double percent = telemetry[cpu ? "cpu_percent" : "utilization_percent"].toDouble(-1);
    const double used = telemetry["used_bytes"].toDouble(-1), total = telemetry["total_bytes"].toDouble(-1);
    const bool hasMemory = used >= 0 && total > 0;
    const QString device = shortDeviceName(telemetry["device"].toString());
    label("sidebarHardwareDevice")->setText(device.isEmpty() ? (cpu ? QStringLiteral("CPU") : QStringLiteral("GPU")) : device);
    const QJsonValue temperature = telemetry["temperature_c"];
    label("sidebarHardwareTemp")->setText(temperature.isDouble() ? QString::number(qRound(temperature.toDouble())) + QStringLiteral("°C") : QString());
    label("sidebarHardwareTemp")->setVisible(temperature.isDouble());
    m_hardware->findChildren<QLabel *>("sidebarMeterLabel").value(0)->setText(cpu ? QStringLiteral("CPU") : QStringLiteral("GPU"));
    m_hardware->findChildren<QLabel *>("sidebarMeterLabel").value(1)->setText(telemetry["kind"].toString(cpu ? "RAM" : "VRAM"));
    label("sidebarGpuValue")->setText(percent >= 0 ? QString::number(qRound(qMin(percent, 100.0))) + QStringLiteral("%") : QStringLiteral("—"));
    m_gpuMeter->setValue(percent >= 0 ? qBound(0, qRound(percent), 100) : 0);
    label("sidebarMemoryValue")->setText(hasMemory ? compactSize(used) : QStringLiteral("—"));
    label("sidebarMemoryValue")->setToolTip(hasMemory ? memoryUse(used, total) : QString());
    // Memory in use is a real share of the total, so it is a determinate bar.
    m_hardwareMeter->setValue(hasMemory ? qBound(0, qRound(used * 100 / total), 100) : 0);
    const QString detail = telemetry["device"].toString();
    m_hardware->setToolTip((detail.isEmpty() ? text : detail + " · " + text) + "\nShow hardware details");
    m_hardware->setAccessibleName(text + ", show hardware details");
}

void Sidebar::applyPresentation() {
    const bool collapsed = m_state.collapsed();
    setProperty("collapsed", collapsed);
    m_layout->setContentsMargins(collapsed ? 8 : 14, 12, collapsed ? 8 : 14, 16);
    m_navigation->setSpacing(collapsed ? kCollapsedNavSpacing : kExpandedNavSpacing);
    m_hardware->setVisible(m_state.showLabels());
    m_profile->setCompact(collapsed);
    for (auto *button : m_buttons) {
        const QString label = button->property("label").toString();
        button->setText(m_state.showLabels() ? label : QString());
        const int panel = button->property("panel").toInt();
        button->setToolTip(collapsed || panel > 8 ? label : label + " · " + Shortcuts::label(Shortcuts::workspace(panel)));
        button->setFixedHeight(collapsed ? kCollapsedNavHeight : kExpandedNavHeight);
    }
    updateCounts();
    // Collapsed, New chat shrinks to a square + at the top of the strip.
    m_newChat->setText(collapsed ? QString() : QStringLiteral("New chat"));
    m_newChat->setProperty("leftAligned", !collapsed);   // alone, the + sits in the middle
    m_newChatKeys->setVisible(!collapsed);
    if (collapsed) m_newChat->setFixedSize(kCollapsedNewChat, kCollapsedNewChat);
    else { m_newChat->setMinimumWidth(0); m_newChat->setMaximumWidth(QWIDGETSIZE_MAX); m_newChat->setFixedHeight(kNewChatHeight); }
    m_layout->setAlignment(m_newChat, collapsed ? Qt::AlignHCenter : Qt::Alignment());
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
        const QColor tone(m_newChat->isEnabled() ? Theme::accentText() : Theme::textMuted());
        m_newChat->setIcon(Theme::coloredIcon("plus", tone, plus));
        m_newChat->setIconSize(QSize(plus, plus));
    }
    for (auto *button : m_buttons) {
        const qreal dpr = devicePixelRatioF();
        QPixmap dot(QSize(6, 6) * dpr);
        dot.setDevicePixelRatio(dpr);
        dot.fill(Qt::transparent);
        QPainter painter(&dot);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(Theme::statusSuccess()));
        painter.drawEllipse(QRectF(0, 0, 6, 6));
        painter.end();
        button->findChild<QLabel *>("navLiveDot")->setPixmap(dot);
    }
    if (m_history) m_history->refreshIcons();
}
