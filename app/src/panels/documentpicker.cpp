#include "panels/documentpicker.h"

#include "theme.h"

#include <QFrame>
#include <QJsonObject>
#include <QListWidget>
#include <QPixmap>
#include <QPushButton>

namespace {

// A name that shortens in the middle, so the start and the file type stay readable in a narrow panel.
class NameLabel : public QLabel {
public:
    NameLabel(const QString &name, QWidget *parent) : QLabel(parent), m_name(name) {
        setObjectName("attachmentChipName");
        setTextFormat(Qt::PlainText);
        setAccessibleName(name);
        setToolTip(name);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setText(name);
    }
protected:
    void resizeEvent(QResizeEvent *event) override {
        QLabel::resizeEvent(event);
        setText(fontMetrics().elidedText(m_name, Qt::ElideMiddle, contentsRect().width()));
    }
private:
    QString m_name;
};

QString kindLabel(const QJsonObject &document) { return document["kind"].toString().toUpper(); }

}  // namespace

DocumentList::DocumentList(QWidget *parent) : QWidget(parent) {
    setObjectName("documentList");
    m_rows = new QVBoxLayout(this);
    m_rows->setContentsMargins(0, 0, 0, 0);
    m_rows->setSpacing(4);
}

void DocumentList::setRows(const QList<Row> &rows) {
    while (auto *item = m_rows->takeAt(0)) {
        // Deleted later: the row's own remove button can be what led here.
        if (auto *widget = item->widget()) { widget->hide(); widget->deleteLater(); }
        delete item;
    }
    for (const auto &row : rows) {
        auto *chip = new QFrame(this);
        chip->setObjectName("attachmentChip");
        chip->setProperty("documentId", row.id);
        auto *line = new QHBoxLayout(chip);
        line->setContentsMargins(8, 4, 4, 4);
        line->setSpacing(6);
        auto *icon = new QLabel(chip);
        icon->setObjectName("attachmentChipIcon");
        icon->setPixmap(Theme::coloredIcon("file-text", QColor(Theme::textSecondary()), 14).pixmap(14, 14));
        icon->setProperty("themeIcon", "file-text");
        line->addWidget(icon);
        auto *text = new QVBoxLayout;
        text->setSpacing(0);
        text->addWidget(new NameLabel(row.name, chip));
        if (!row.note.isEmpty()) {
            auto *note = new QLabel(row.note, chip);
            note->setObjectName(row.problem ? "blueprintError" : "attachmentChipMeta");
            note->setTextFormat(Qt::PlainText);
            note->setWordWrap(true);
            text->addWidget(note);
        }
        line->addLayout(text, 1);
        auto *remove = new QPushButton(chip);
        remove->setObjectName("attachmentChipRemove");
        remove->setProperty("conversationIcon", true);
        remove->setProperty("themeIcon", "x");
        remove->setIcon(Theme::coloredIcon("x", QColor(Theme::textSecondary()), 14));
        remove->setIconSize(QSize(14, 14));
        remove->setFixedSize(22, 22);
        remove->setAutoDefault(false);
        remove->setCursor(Qt::PointingHandCursor);
        remove->setAccessibleName("Remove " + row.name);
        remove->setToolTip("Remove " + row.name);
        connect(remove, &QPushButton::clicked, this, [this, id = row.id] { emit removed(id); });
        line->addWidget(remove, 0, Qt::AlignVCenter);
        m_rows->addWidget(chip);
        chip->show();  // now, so the list's size hint counts it
    }
    setVisible(!rows.isEmpty());
}

DocumentPickerDialog::DocumentPickerDialog(const QJsonArray &documents, const QStringList &chosen, const QString &error,
                                           QWidget *parent)
    : Ui::LibraryDialog(parent, "Choose documents", "Use documents") {
    setObjectName("documentPicker");
    m_filter = new QLineEdit(this);
    m_filter->setObjectName("documentPickerFilter");
    m_filter->setPlaceholderText("Find a document");
    m_filter->setAccessibleName("Find a document");
    m_filter->setClearButtonEnabled(true);
    form()->addWidget(m_filter);
    m_list = new QListWidget(this);
    m_list->setObjectName("choiceList");
    m_list->setAccessibleName("Knowledge documents");
    m_list->setSelectionMode(QAbstractItemView::MultiSelection);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setTextElideMode(Qt::ElideMiddle);
    m_list->setMinimumHeight(240);
    for (const auto &value : documents) {
        const auto document = value.toObject();
        const auto kind = kindLabel(document);
        auto *item = new QListWidgetItem(document["name"].toString() + (kind.isEmpty() ? QString() : " · " + kind), m_list);
        item->setData(Qt::UserRole, document["id"].toString());
        item->setToolTip(document["path"].toString().isEmpty() ? document["name"].toString() : document["path"].toString());
        item->setSelected(chosen.contains(document["id"].toString()));
    }
    form()->addWidget(m_list, 1);
    m_count = new QLabel(this);
    m_count->setObjectName("hubMeta");
    m_count->setWordWrap(true);
    form()->addWidget(m_count);
    acceptButton()->setObjectName("documentPickerAccept");
    addActions();

    const bool empty = documents.isEmpty();
    m_filter->setVisible(!empty);
    m_list->setVisible(!empty);
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString &text) {
        for (int i = 0; i < m_list->count(); ++i)
            m_list->item(i)->setHidden(!m_list->item(i)->text().contains(text.trimmed(), Qt::CaseInsensitive));
    });
    connect(m_list, &QListWidget::itemSelectionChanged, this, &DocumentPickerDialog::refresh);
    refresh();
    if (!error.isEmpty()) m_count->setText(error);
    else if (empty) m_count->setText("Knowledge has no documents yet. Add them in Knowledge first.");
    else m_filter->setFocus();
}

QStringList DocumentPickerDialog::chosen() const {
    QStringList ids;
    for (int i = 0; i < m_list->count(); ++i)
        if (m_list->item(i)->isSelected()) ids << m_list->item(i)->data(Qt::UserRole).toString();
    return ids;
}

void DocumentPickerDialog::refresh() {
    // A tick beside each chosen document, so the choice does not rest on the highlight color alone.
    QPixmap blank(16, 16);
    blank.fill(Qt::transparent);
    const auto tick = Theme::coloredIcon("check", QColor(Theme::accentLabel()), 16);
    for (int i = 0; i < m_list->count(); ++i)
        m_list->item(i)->setIcon(m_list->item(i)->isSelected() ? tick : QIcon(blank));
    const auto count = m_list->selectedItems().size();
    m_count->setText(count > kLimit ? QString("Choose at most %1 documents. You chose %2.").arg(kLimit).arg(count)
                     : count ? QString("%1 chosen").arg(count) : QString("Click the documents to use."));
    acceptButton()->setEnabled(count > 0 && count <= kLimit);
}
