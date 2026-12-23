#include "widgets/profilemenu.h"
#include "widgets/shortcuts.h"
#include "theme.h"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QSettings>
#include <QWidgetAction>

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QVBoxLayout>

namespace {
constexpr int kCompactSide = 36;   // the collapsed strip's inner width
// A shortcut as the menu shows it: "Ctrl ," rather than "Ctrl+,".
QString hintKeys(const QKeySequence &keys) {
    return keys.toString(QKeySequence::NativeText).replace('+', ' ');
}
}

ProfileMenu::ProfileMenu(QWidget *parent)
    : Button(parent), m_avatar(new QLabel(this)), m_name(new QLabel(this)),
      m_subtitle(new QLabel(tr("Settings and help"), this)), m_chevrons(new QLabel(this)), m_menu(new QMenu(this)) {
    setObjectName("profileButton");
    setFlat(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setFixedHeight(44);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_avatar->setObjectName("profileAvatar");
    m_avatar->setAlignment(Qt::AlignCenter);
    m_avatar->setFixedSize(28, 28);
    m_name->setObjectName("profileButtonName");
    m_subtitle->setObjectName("profileButtonHint");
    for (auto *label : {m_avatar, m_name, m_subtitle}) label->setAttribute(Qt::WA_TransparentForMouseEvents);
    for (auto *label : {m_name, m_subtitle}) label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(6, 0, 6, 0);
    row->setSpacing(10);
    row->addWidget(m_avatar);
    auto *text = new QVBoxLayout;
    text->setContentsMargins(0, 0, 0, 0);
    text->setSpacing(0);
    text->addWidget(m_name);
    text->addWidget(m_subtitle);
    row->addLayout(text, 1);
    // S10: an up-down chevron says the row opens a menu.
    m_chevrons->setObjectName("profileChevrons");
    m_chevrons->setFixedSize(16, 16);
    m_chevrons->setAttribute(Qt::WA_TransparentForMouseEvents);
    row->addWidget(m_chevrons);
    refreshIcon();

    m_menu->setObjectName("profileMenu");
    // P1: who this is and where the data lives, over a divider.
    auto *header = new QWidget(m_menu);
    header->setObjectName("profileMenuHeader");
    auto *headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(12, 8, 12, 8);
    headerLayout->setSpacing(1);
    m_menuName = new QLabel(header);
    m_menuName->setObjectName("profileMenuName");
    m_menuDetail = new QLabel(tr("Local profile"), header);
    m_menuDetail->setObjectName("profileMenuDetail");
    headerLayout->addWidget(m_menuName);
    headerLayout->addWidget(m_menuDetail);
    auto *headerAction = new QWidgetAction(m_menu);
    headerAction->setDefaultWidget(header);
    headerAction->setEnabled(false);
    m_menu->addAction(headerAction);
    m_menu->addSeparator();
    // P2, P3: an icon on every item and a hint at the right (a key, the current theme, the version).
    // The keys themselves are window shortcuts (MainWindow), so the menu only names them.
    m_settings = m_menu->addAction(tr("Settings") + "\t" + hintKeys(Shortcuts::settings()), this, &ProfileMenu::settingsRequested);
    m_theme = m_menu->addMenu(tr("Theme"));
    m_theme->addAction(tr("Light"), this, [this] { emit themeRequested("light"); });
    m_theme->addAction(tr("Dark"), this, [this] { emit themeRequested("dark"); });
    m_theme->addAction(tr("System"), this, [this] { emit themeRequested("system"); });
    m_shortcuts = m_menu->addAction(tr("Keyboard shortcuts") + "\t" + hintKeys(Shortcuts::keyboardShortcuts()), this, &ProfileMenu::shortcutsRequested);
    m_menu->addSeparator();   // P4: settings above, help below
    m_help = m_menu->addAction(tr("Help and docs") + "\tF1", this, &ProfileMenu::helpRequested);
    // "v0.3" from the build label ("v0.3-preview" or "0.3.1"): major and minor only.
    QString version = QCoreApplication::applicationVersion().section('-', 0, 0).section('.', 0, 1);
    if (version.startsWith('v')) version.remove(0, 1);
    m_whatsNew = m_menu->addAction(tr("What's new") + (version.isEmpty() ? QString() : "\tv" + version), this, &ProfileMenu::whatsNewRequested);
    m_updates = m_menu->addAction(tr("Check for updates"), this, &ProfileMenu::updatesRequested);
    m_about = m_menu->addAction(tr("About Magnite"), this, &ProfileMenu::aboutRequested);
    connect(this, &QPushButton::clicked, this, &ProfileMenu::openMenu);
    setProfileName({});
    refreshIcon();
}

void ProfileMenu::setProfileName(const QString &name) {
    const QString shown = name.trimmed().isEmpty() ? tr("Profile") : name.trimmed();
    m_name->setText(shown);
    m_menuName->setText(shown);
    m_avatar->setText(shown.left(1).toUpper());
    setAccessibleName(tr("%1, settings and help").arg(shown));
    setToolTip(tr("%1 · Settings and help").arg(shown));
}

QString ProfileMenu::profileName() const { return m_name->text(); }

void ProfileMenu::setCompact(bool compact) {
    m_name->setVisible(!compact);
    m_subtitle->setVisible(!compact);
    m_chevrons->setVisible(!compact);
    // Collapsed, the row is a square around the avatar (as New chat is around its +), so the hover fill is even on all
    // sides. The margins centre it: the empty text column still takes the stretch, so an alignment would leave it at the left.
    const int inset = compact ? (kCompactSide - m_avatar->width()) / 2 : 6;
    layout()->setContentsMargins(inset, 0, inset, 0);
    layout()->setSpacing(compact ? 0 : 10);
    setFixedHeight(compact ? kCompactSide : 44);
}

void ProfileMenu::setDataDirectory(const QString &path) {
    QString shown = QDir::cleanPath(path);
    const QString home = QDir::cleanPath(QDir::homePath());
    if (shown == home || shown.startsWith(home + '/')) shown = '~' + shown.mid(home.size());
    m_menuDetail->setText(shown.isEmpty() ? tr("Local profile") : tr("Local profile · %1").arg(QDir::toNativeSeparators(shown)));
}

void ProfileMenu::openMenu() {
    // The theme hint names the stored choice: Light, Dark or System.
    const QString mode = QSettings().value("appearance/themeMode", "system").toString();
    const QString value = mode == "light" ? tr("Light") : mode == "dark" ? tr("Dark") : tr("System");
    m_theme->menuAction()->setText(tr("Theme") + "\t" + value);
    refreshIcon();
    // P5: opens upward from the footer, lined up with the sidebar's cards and at least as wide (wider when its
    // hints need the room), its bottom just above this row.
    const auto *sidebar = parentWidget();
    const QWidget *card = sidebar ? sidebar->findChild<QWidget *>("sidebarHardware") : nullptr;
    m_menu->setMinimumWidth(0);
    m_menu->setMaximumWidth(QWIDGETSIZE_MAX);
    const int width = qMax(card && card->isVisible() ? card->width() : this->width(), m_menu->sizeHint().width());
    m_menu->setFixedWidth(width);
    m_menu->adjustSize();
    const int left = card && card->isVisible() ? card->mapToGlobal(QPoint(0, 0)).x() : mapToGlobal(QPoint(0, 0)).x();
    m_menu->popup(QPoint(left, mapToGlobal(QPoint(0, 0)).y() - m_menu->sizeHint().height() - 4));
    m_menu->setActiveAction(m_settings);
}

void ProfileMenu::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) {
        openMenu();
        return;
    }
    Button::keyPressEvent(event);
}

void ProfileMenu::refreshIcon() {
    m_chevrons->setPixmap(Theme::coloredIcon("chevrons-up-down", QColor(Theme::textMuted()), 16).pixmap(16, 16));
    if (!m_settings) return;   // the menu is built after the row
    const QColor tone(Theme::textSecondary());
    const QList<QPair<QAction *, const char *>> icons{{m_settings, "settings"}, {m_theme->menuAction(), Theme::isDark() ? "moon" : "sun"},
                                                      {m_shortcuts, "keyboard"}, {m_help, "circle-help"}, {m_whatsNew, "sparkles"},
                                                      {m_updates, "refresh-cw"}, {m_about, "info"}};
    for (const auto &[action, icon] : icons) action->setIcon(Theme::coloredIcon(icon, tone, 16));
}

void ProfileMenu::changeEvent(QEvent *event) {
    Button::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) refreshIcon();
}
