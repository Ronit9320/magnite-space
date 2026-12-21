#include "widgets/searchfield.h"
#include "theme.h"
#include "widgets/uikit.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>

SearchField::SearchField(QWidget *parent)
    : Button(parent), m_placeholder(new QLabel(tr("Search chats, models, adapters, runs, blueprints…"), this)),
      m_hint(UiKit::keycap(tr("Ctrl K"), this)), m_icon(new QLabel(this)) {
    setObjectName("globalSearch");
    setProperty("outlined", true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setFixedHeight(32);
    setMinimumWidth(220);
    setMaximumWidth(480);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName(tr("Search (Ctrl+K)"));
    setToolTip(tr("Search chats, models, adapters, runs and blueprints (Ctrl+K)"));
    m_placeholder->setObjectName("globalSearchPlaceholder");
    m_placeholder->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    for (auto *label : {m_placeholder, m_hint}) label->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(12, 0, 10, 0);
    row->setSpacing(8);
    m_icon->setObjectName("globalSearchIcon");
    m_icon->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_icon->setFixedSize(15, 15);
    row->addWidget(m_icon);
    row->addWidget(m_placeholder, 1);
    row->addWidget(m_hint);
    refreshIcon();
    connect(this, &QPushButton::clicked, this, &SearchField::activated);
}

QString SearchField::placeholderText() const { return m_placeholder->text(); }

void SearchField::setOpen(bool open) {
    if (m_open == open) return;
    m_open = open;
    setProperty("outlined", open ? QVariant(QStringLiteral("accent")) : QVariant(true));
    for (auto *part : {m_placeholder, m_hint, m_icon}) part->setVisible(!open);
    update();
}

void SearchField::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        emit activated();
        return;
    }
    Button::keyPressEvent(event);
}

void SearchField::changeEvent(QEvent *event) {
    Button::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) refreshIcon();
}

void SearchField::refreshIcon() {
    m_icon->setPixmap(Theme::coloredIcon("search", QColor(Theme::textSecondary()), 15).pixmap(15, 15));
}
