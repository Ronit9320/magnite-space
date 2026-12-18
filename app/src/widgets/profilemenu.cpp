#include "widgets/profilemenu.h"
#include "widgets/shortcuts.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QVBoxLayout>

ProfileMenu::ProfileMenu(QWidget *parent)
    : Button(parent), m_avatar(new QLabel(this)), m_name(new QLabel(this)),
      m_subtitle(new QLabel(tr("Settings and help"), this)), m_menu(new QMenu(this)) {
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

    m_menu->setObjectName("profileMenu");
    auto *settings = m_menu->addAction(tr("Settings"), this, &ProfileMenu::settingsRequested);
    settings->setShortcut(Shortcuts::settings());
    auto *theme = m_menu->addMenu(tr("Theme"));
    theme->addAction(tr("Light"), this, [this] { emit themeRequested("light"); });
    theme->addAction(tr("Dark"), this, [this] { emit themeRequested("dark"); });
    theme->addAction(tr("System"), this, [this] { emit themeRequested("system"); });
    m_menu->addAction(tr("Keyboard shortcuts"), this, &ProfileMenu::shortcutsRequested);
    m_menu->addSeparator();
    auto *help = m_menu->addAction(tr("Help and docs"), this, &ProfileMenu::helpRequested);
    help->setShortcut(QKeySequence(Qt::Key_F1));
    m_menu->addAction(tr("What's new"), this, &ProfileMenu::whatsNewRequested);
    m_menu->addAction(tr("Check for updates"), this, &ProfileMenu::updatesRequested);
    m_menu->addAction(tr("About Magnite"), this, &ProfileMenu::aboutRequested);
    connect(this, &QPushButton::clicked, this, &ProfileMenu::openMenu);
    setProfileName({});
}

void ProfileMenu::setProfileName(const QString &name) {
    const QString shown = name.trimmed().isEmpty() ? tr("Profile") : name.trimmed();
    m_name->setText(shown);
    m_avatar->setText(shown.left(1).toUpper());
    setAccessibleName(tr("%1, settings and help").arg(shown));
    setToolTip(tr("%1 · Settings and help").arg(shown));
}

QString ProfileMenu::profileName() const { return m_name->text(); }

void ProfileMenu::setCompact(bool compact) {
    m_name->setVisible(!compact);
    m_subtitle->setVisible(!compact);
    layout()->setContentsMargins(compact ? 0 : 6, 0, compact ? 0 : 6, 0);
    static_cast<QHBoxLayout *>(layout())->setAlignment(m_avatar, compact ? Qt::AlignHCenter : Qt::Alignment());
}

void ProfileMenu::openMenu() {
    // Opens upward from the footer, where there is room.
    m_menu->adjustSize();
    const QPoint at = mapToGlobal(QPoint(0, -m_menu->sizeHint().height() - 4));
    m_menu->popup(at);
    m_menu->setActiveAction(m_menu->actions().value(0));
}

void ProfileMenu::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) {
        openMenu();
        return;
    }
    Button::keyPressEvent(event);
}
