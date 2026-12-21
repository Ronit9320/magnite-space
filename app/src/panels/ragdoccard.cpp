#include "panels/ragdoccard.h"
#include "textformat.h"

#include "theme.h"

#include <QHBoxLayout>
#include "widgets/toggleswitch.h"
#include <QIcon>
#include <QLabel>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QStyle>
#include <QVBoxLayout>

namespace {

// Per-kind tint for the shared file-text glyph so pdf/txt/md/html read
// as distinct document types without shipping four SVG assets.
QColor typeColor(const QString &kind) {
    Q_UNUSED(kind);
    return QColor(Theme::accentPrimary());
}

}  // namespace

RagDocCard::RagDocCard(const QJsonObject &data, QWidget *parent)
    : QFrame(parent)
    , m_id(data.value("id").toString())
    , m_path(data.value("path").toString())
    , m_selected(false)
{
    setObjectName(QStringLiteral("ragDocCard"));
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(m_id);
    setAccessibleDescription("Press Space to select");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    const QString name = data.value("name").toString();
    const QString kind = data.value("kind").toString().toLower();
    const int chunks = data.value("chunks").toInt();

    auto *row = new QHBoxLayout(this);
    m_row = row;
    row->setContentsMargins(14, 10, 14, 10);
    row->setSpacing(8);

    const QIcon icon = Theme::coloredIcon(QStringLiteral("file-text"), typeColor(kind), 18);
    m_source = new ToggleSwitch({}, this);
    m_source->setAccessibleName("Use " + (name.isEmpty() ? m_id : name));
    row->addWidget(m_source, 0, Qt::AlignVCenter);
    if (!icon.isNull()) {
        auto *iconLabel = new QLabel(this);
        iconLabel->setPixmap(icon.pixmap(18, 18));
        row->addWidget(iconLabel, 0, Qt::AlignVCenter);
    }

    auto *text = new QVBoxLayout();
    text->setSpacing(2);
    auto *nameLabel = m_name = new QLabel(name.isEmpty() ? m_id : name, this);
    nameLabel->setObjectName(QStringLiteral("bodyLabel"));
    nameLabel->setWordWrap(true);
    nameLabel->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    nameLabel->setToolTip(name);
    text->addWidget(nameLabel);
    const QString meta = m_path.isEmpty()
        ? QStringLiteral("uploaded · ") + countOf(chunks, "passage")
        : countOf(chunks, "passage");
    auto *pathLabel = m_meta = new QLabel(meta, this);
    pathLabel->setObjectName(QStringLiteral("cardMeta"));
    pathLabel->setWordWrap(true);
    pathLabel->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    pathLabel->setToolTip(m_path.isEmpty() ? meta : m_path);
    text->addWidget(pathLabel);
    row->addLayout(text, 1);

    m_passages = new QLabel(countOf(chunks, "passage"), this);
    m_passages->setObjectName(QStringLiteral("ragSourcePassages"));
    m_passages->hide();
    row->addWidget(m_passages, 0, Qt::AlignVCenter);
    auto *tag = m_tag = new QLabel(kind.isEmpty() ? QStringLiteral("FILE")
                                          : kind.toUpper(), this);
    tag->setObjectName(QStringLiteral("adapterPill"));
    row->addWidget(tag, 0, Qt::AlignVCenter);
    for (auto *label : findChildren<QLabel *>()) {
        label->setTextFormat(Qt::PlainText);
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
    }
}

void RagDocCard::setSelected(bool selected) {
    if (m_selected == selected) return;
    m_selected = selected;
    setProperty("selected", selected);
    setAccessibleDescription(selected ? "Selected. Press Space to select." : "Press Space to select.");
    style()->unpolish(this);
    style()->polish(this);
    update();
}

void RagDocCard::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && !m_compact) {
        setFocus(Qt::MouseFocusReason);
        emit cardClicked(this, event->modifiers().testFlag(Qt::ControlModifier));
        event->accept();
        return;
    }
    QFrame::mousePressEvent(event);
}

void RagDocCard::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (!event->isAutoRepeat()) emit cardClicked(this, event->modifiers().testFlag(Qt::ControlModifier));
        event->accept();
        return;
    }
    QFrame::keyPressEvent(event);
}

void RagDocCard::setCompact(bool compact) {
    // K3: in the chat's pane a source is one row: icon, name, passages at the right. No switch, no type tag.
    m_compact = compact;
    setProperty("compact", compact);
    m_source->setVisible(!compact);
    m_tag->setVisible(!compact);
    m_meta->setVisible(!compact);
    m_passages->setVisible(compact);
    m_name->setWordWrap(!compact);
    m_row->setContentsMargins(compact ? 6 : 14, compact ? 6 : 10, compact ? 4 : 14, compact ? 6 : 10);
    setFocusPolicy(compact ? Qt::NoFocus : Qt::StrongFocus);
    setCursor(compact ? Qt::ArrowCursor : Qt::PointingHandCursor);
    style()->unpolish(this);
    style()->polish(this);
}
