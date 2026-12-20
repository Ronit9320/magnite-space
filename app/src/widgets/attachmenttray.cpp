#include "widgets/attachmenttray.h"

#include "theme.h"
#include "widgets/flowlayout.h"

#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QSet>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMimeData>
#include <QPushButton>
#include <QStandardPaths>
#include <QUrl>

namespace {
constexpr int kNameWidth = 150;

QString kindLabel(const QString &kind) {
    if (kind == "pdf") return QStringLiteral("PDF");
    if (kind == "html") return QStringLiteral("HTML");
    if (kind == "md") return QStringLiteral("Markdown");
    if (kind == "folder") return QStringLiteral("Folder");
    if (kind == "text" || kind.isEmpty()) return QStringLiteral("Text");
    return QStringLiteral("File");
}

// Local files in a drag, or nothing when anything else is in it.
QStringList localFiles(const QMimeData *mime) {
    QStringList out;
    if (!mime || !mime->hasUrls()) return out;
    for (const QUrl &url : mime->urls()) {
        if (!url.isLocalFile()) return {};
        out << url.toLocalFile();
    }
    return out;
}

QString key(const QString &path) {
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}
}  // namespace

QWidget *attachmentChip(const Attachment &item, QWidget *parent, std::function<void()> onRemove, bool reading) {
    auto *chip = new QFrame(parent);
    chip->setObjectName("attachmentChip");
    chip->setToolTip(item.path.isEmpty() ? item.name : item.path);
    auto *row = new QHBoxLayout(chip);
    row->setContentsMargins(8, 4, onRemove ? 4 : 10, 4);
    row->setSpacing(6);
    auto *icon = new QLabel(chip);
    icon->setObjectName("attachmentChipIcon");
    const QString iconName = item.kind == "folder" ? "folder" : "file-text";
    icon->setPixmap(Theme::coloredIcon(iconName, QColor(Theme::textSecondary()), 14).pixmap(14, 14));
    icon->setProperty("themeIcon", iconName);
    row->addWidget(icon);
    auto *text = new QVBoxLayout;
    text->setSpacing(0);
    auto *name = new QLabel(chip);
    name->setObjectName("attachmentChipName");
    name->setText(name->fontMetrics().elidedText(item.name, Qt::ElideMiddle, kNameWidth));
    name->setAccessibleName(item.name);
    auto *meta = new QLabel(chip);
    meta->setObjectName("attachmentChipMeta");
    meta->setText(reading ? QStringLiteral("Reading…")
                          : item.bytes > 0 ? kindLabel(item.kind) + " · " + Attachments::sizeLabel(item.bytes)
                                           : kindLabel(item.kind));
    text->addWidget(name);
    text->addWidget(meta);
    row->addLayout(text, 1);
    if (onRemove) {
        auto *remove = new QPushButton(chip);
        remove->setObjectName("attachmentChipRemove");
        remove->setProperty("conversationIcon", true);
        remove->setProperty("themeIcon", "x");
        remove->setIcon(Theme::coloredIcon("x", QColor(Theme::textSecondary()), 14));
        remove->setIconSize(QSize(14, 14));
        remove->setFixedSize(22, 22);
        remove->setCursor(Qt::PointingHandCursor);
        remove->setAccessibleName("Remove " + item.name);
        remove->setToolTip("Remove " + item.name);
        QObject::connect(remove, &QPushButton::clicked, chip, [onRemove] { onRemove(); });
        row->addWidget(remove, 0, Qt::AlignVCenter);
    }
    return chip;
}

QWidget *attachmentChipRow(const QList<Attachment> &items, QWidget *parent) {
    if (items.isEmpty()) return nullptr;
    auto *host = new QWidget(parent);
    host->setObjectName("messageAttachments");
    auto *row = new QHBoxLayout(host);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(6);
    row->addStretch(1);
    for (const auto &item : items) row->addWidget(attachmentChip(item, host));
    return host;
}

AttachmentTray::AttachmentTray(Mode mode, QWidget *parent) : QObject(parent), m_mode(mode) {
    m_button = new QPushButton(parent);
    m_button->setObjectName("composerAttach");
    m_button->setProperty("conversationIcon", true);
    m_button->setProperty("themeIcon", "paperclip");   // C2: a paperclip, as in the mockup
    m_button->setIcon(Theme::coloredIcon("paperclip", QColor(Theme::textSecondary()), 18));
    m_button->setIconSize(QSize(18, 18));
    m_button->setFixedSize(34, 34);
    m_button->setCursor(Qt::PointingHandCursor);
    m_button->setAccessibleName("Attach files");
    m_button->setToolTip(mode == Mode::Extract
        ? "Attach files\nText, Markdown, code, PDF and HTML. You can also drop files here."
        : "Attach a file");
    connect(m_button, &QPushButton::clicked, this, &AttachmentTray::pick);

    m_chips = new QWidget(parent);
    m_chips->setObjectName("attachmentChips");
    auto *flow = new FlowLayout(m_chips, 6, 6);
    flow->setContentsMargins(0, 0, 0, 0);
    flow->setColumnMinimumWidth(200);
    flow->setMaximumColumns(4);
    m_chips->hide();
    m_lastFolder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
}

void AttachmentTray::addDropTarget(QWidget *target) {
    target->setAcceptDrops(true);
    target->installEventFilter(this);
}

bool AttachmentTray::eventFilter(QObject *watched, QEvent *event) {
    switch (event->type()) {
    case QEvent::DragEnter:
    case QEvent::DragMove: {
        auto *drag = static_cast<QDragMoveEvent *>(event);
        if (localFiles(drag->mimeData()).isEmpty()) break;
        drag->setDropAction(Qt::CopyAction);
        drag->accept();
        return true;
    }
    case QEvent::Drop: {
        auto *drop = static_cast<QDropEvent *>(event);
        const QStringList files = localFiles(drop->mimeData());
        if (files.isEmpty()) break;
        drop->setDropAction(Qt::CopyAction);
        drop->accept();
        if (m_button->isEnabled()) addPaths(files);
        else emit warning(m_button->toolTip());
        return true;
    }
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

void AttachmentTray::pick() {
    QStringList paths;
    if (m_picker) {
        paths = m_picker();
    } else {
        paths = QFileDialog::getOpenFileNames(m_button->window(), "Attach files", m_lastFolder,
            "Supported files (*.txt *.md *.markdown *.pdf *.html *.htm *.json *.csv *.py *.js *.ts *.cpp *.h *.c "
            "*.java *.go *.rs *.rb *.sh *.sql *.yaml *.yml *.toml *.xml *.log);;All files (*)");
    }
    if (paths.isEmpty()) return;
    m_lastFolder = QFileInfo(paths.first()).absolutePath();
    addPaths(paths);
}

void AttachmentTray::addPaths(const QStringList &paths) {
    emit warning(QString());
    m_warnings.clear();
    QSet<QString> seen;
    for (const auto &entry : m_entries) seen.insert(key(entry.item.path));
    for (const QString &path : paths) {
        const QString name = QFileInfo(path).fileName();
        if (seen.contains(key(path))) {
            m_warnings << name + " is already attached.";
            continue;
        }
        if (m_entries.size() >= Attachments::kMaxPerMessage) {
            m_warnings << QString("You can attach up to %1 files to one message.").arg(Attachments::kMaxPerMessage);
            break;
        }
        seen.insert(key(path));
        if (m_mode == Mode::PathOnly) {
            QString error;
            const auto item = m_pathHandler ? m_pathHandler(path, &error) : std::nullopt;
            if (!item) { m_warnings << (error.isEmpty() ? name + " can't be attached here." : error); continue; }
            m_entries.append({m_nextId++, *item, false});
            continue;
        }
        if (!m_extractor) { m_warnings << "Attachments need the local service."; break; }
        Entry entry{m_nextId++, {}, true};
        entry.item.name = name;
        entry.item.path = QFileInfo(path).absoluteFilePath();
        m_entries.append(entry);
        const quint64 id = entry.id;
        m_extractor(path, m_reserve, [self = QPointer(this), id](int status, const QJsonObject &body) {
            if (self) self->finish(id, status, body);
        });
    }
    rebuild();
    emit changed();
    flushWarnings();
}

void AttachmentTray::finish(quint64 id, int status, const QJsonObject &body) {
    const int index = indexOf(id);
    if (index < 0) return;   // removed or cleared while it was being read
    const QString name = m_entries[index].item.name;
    if (status != 200) {
        m_entries.removeAt(index);
        const QJsonObject detail = body.value("detail").toObject();
        QString message = detail.value("message").toString();
        if (message.isEmpty() && body.value("detail").isString()) message = name + ": " + body.value("detail").toString();
        m_warnings << (message.isEmpty() ? name + " couldn't be read." : message);
    } else {
        Attachment item = Attachments::fromExtract(body);
        if (item.name.isEmpty()) item.name = name;
        m_contextLimit = body.value("context_limit").toInt(0);   // null: no model loaded, so no combined check
        m_entries[index].item = item;
        m_entries[index].reading = false;
        enforceFit();
    }
    rebuild();
    emit changed();
    flushWarnings();
}

// The files must also fit together. Walking them in the order they were added refuses the newest ones,
// whichever finished reading first.
void AttachmentTray::enforceFit() {
    if (m_contextLimit <= 0) return;
    const int room = m_contextLimit - m_reserve;
    const QLocale numbers(QLocale::English);
    int sum = 0;
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].reading) continue;
        const Attachment &item = m_entries[i].item;
        if (sum + item.tokens <= room) { sum += item.tokens; continue; }
        m_warnings << QString("%1 doesn't fit with the other attachments: together they are about %2 tokens; "
                              "the loaded model holds %3 (with %4 kept for the reply).")
                          .arg(item.name, numbers.toString(sum + item.tokens), numbers.toString(m_contextLimit),
                               numbers.toString(m_reserve));
        m_entries.removeAt(i--);
    }
}

void AttachmentTray::flushWarnings() {
    if (busy() || m_warnings.isEmpty()) return;
    emit warning(m_warnings.join('\n'));
    m_warnings.clear();
}

void AttachmentTray::remove(int index) {
    if (index < 0 || index >= m_entries.size()) return;
    m_entries.removeAt(index);
    rebuild();
    emit changed();
    flushWarnings();
}

void AttachmentTray::clear() {
    if (m_entries.isEmpty()) return;
    m_entries.clear();
    m_warnings.clear();
    rebuild();
    emit changed();
}

QList<Attachment> AttachmentTray::attachments() const {
    QList<Attachment> out;
    for (const auto &entry : m_entries)
        if (!entry.reading) out.append(entry.item);
    return out;
}

bool AttachmentTray::busy() const {
    for (const auto &entry : m_entries)
        if (entry.reading) return true;
    return false;
}

int AttachmentTray::indexOf(quint64 id) const {
    for (int i = 0; i < m_entries.size(); ++i)
        if (m_entries[i].id == id) return i;
    return -1;
}

void AttachmentTray::rebuild() {
    auto *layout = m_chips->layout();
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *w = item->widget()) { w->hide(); w->deleteLater(); }
        delete item;
    }
    for (const auto &entry : m_entries) {
        const quint64 id = entry.id;
        QWidget *chip = attachmentChip(entry.item, m_chips, [this, id] { remove(indexOf(id)); }, entry.reading);
        layout->addWidget(chip);
        chip->show();   // a child added to an already visible row is not shown on its own
    }
    m_chips->setVisible(!m_entries.isEmpty());
    m_chips->updateGeometry();
}
