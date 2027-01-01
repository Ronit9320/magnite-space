#include "widgets/uikit.h"
#include "widgets/searchpalette.h"
#include "searchitems.h"
#include "theme.h"
#include "widgets/searchfield.h"

#include <QApplication>
#include <QButtonGroup>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QVBoxLayout>

namespace {

constexpr int kWidth = 640;
constexpr int kRowHeight = 36;
constexpr int kCardGap = 4;   // between the title-bar field and the results card

struct Kind { QString id, chip, heading, label, icon; };

const QList<Kind> &kinds() {
    static const QList<Kind> list = {
        {"command", {}, "Commands", "Command", "chevron-right"},
        {"chat", "Chats", "Chats", "Chat", "message-circle"},
        {"model", "Models", "Models", "Model", "box"},
        {"adapter", "Adapters", "Adapters", "Adapter", "sliders-horizontal"},
        {"dataset", "Datasets", "Datasets", "Dataset", "database"},
        {"run", "Runs", "Training runs", "Training run", "chart-line"},
        {"blueprint", "Blueprints", "Blueprints", "Blueprint", "workflow"},
        {"knowledge", "Knowledge", "Knowledge", "Knowledge", "file-text"},
        {"setting", "Settings", "Settings", "Setting", "settings"},
        {"help", "Help", "Help", "Help article", "info"},
    };
    return list;
}

Kind kindOf(const QString &id) {
    for (const auto &kind : kinds()) if (kind.id == id) return kind;
    return {id, id, id, id, "search"};
}

QLabel *label(const QString &text, const QString &name, QWidget *parent) {
    auto *l = new QLabel(text, parent);
    l->setObjectName(name);
    return l;
}

// A row's title: elided to `width`, the match drawn in the accent when it is still visible.
class TitleLabel : public QLabel {
public:
    TitleLabel(const SearchHit &hit, QWidget *parent) : QLabel(parent), m_hit(hit) {
        setObjectName("searchPaletteTitle");
        setTextFormat(Qt::RichText);
        // Its whole title's width when there is room (the meta follows it, SP4); it elides when there is not.
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        setMinimumWidth(40);
        setToolTip(hit.item.title);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        update();
    }
    QString plainShown() const { return m_shown; }
    QSize sizeHint() const override { return {fontMetrics().horizontalAdvance(m_hit.item.title) + 2, QLabel::sizeHint().height()}; }
    QSize minimumSizeHint() const override { return {40, QLabel::minimumSizeHint().height()}; }

protected:
    void resizeEvent(QResizeEvent *event) override { QLabel::resizeEvent(event); refresh(); }
    void changeEvent(QEvent *event) override {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::PaletteChange) refresh();
    }

private:
    void refresh() {
        const QString title = m_hit.item.title;
        m_shown = fontMetrics().elidedText(title, Qt::ElideRight, qMax(0, width()));
        const int visible = m_shown.endsWith(QChar(0x2026)) && m_shown != title ? int(m_shown.size()) - 1 : int(title.size());
        QString html;
        const int at = m_hit.matchStart, end = m_hit.matchStart + m_hit.matchLength;
        if (at >= 0 && end <= visible) {
            html = m_shown.left(at).toHtmlEscaped() +
                   QString("<span style=\"color:%1\">%2</span>").arg(Theme::accentLabel(), m_shown.mid(at, m_hit.matchLength).toHtmlEscaped()) +
                   m_shown.mid(end).toHtmlEscaped();
        } else {
            html = m_shown.toHtmlEscaped();
        }
        if (html != text()) setText(html);
    }
    SearchHit m_hit;
    QString m_shown;
};

// A row's meta or quoted snippet, right after the title (SP4): its whole text when there is room, elided with … when not.
class MetaLabel : public QLabel {
public:
    MetaLabel(const QString &text, QWidget *parent) : QLabel(parent), m_full(text) {
        setObjectName("searchPaletteMeta");
        setTextFormat(Qt::PlainText);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        setToolTip(text);
        setText(text);
    }
    QSize sizeHint() const override { return {fontMetrics().horizontalAdvance(m_full) + 2, QLabel::sizeHint().height()}; }
    QSize minimumSizeHint() const override { return {0, QLabel::minimumSizeHint().height()}; }

protected:
    void resizeEvent(QResizeEvent *event) override {
        QLabel::resizeEvent(event);
        const QString shown = fontMetrics().elidedText(m_full, Qt::ElideRight, qMax(0, width()));
        if (shown != text()) setText(shown);
    }

private:
    QString m_full;
};

}  // namespace

SearchPalette::SearchPalette(SearchIndex *index, QWidget *anchor)
    : QFrame(anchor ? anchor->window() : nullptr), m_anchor(anchor), m_index(index) {
    setObjectName("searchPalette");
    setFixedWidth(kWidth);
    hide();

    // SP3: the input sits inside the title-bar field (which turns its outline orange while this is open); the
    // results card drops just below the field, centred on it.
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(kCardGap);
    m_card = new QFrame(this);
    m_card->setObjectName("searchPaletteCard");
    m_card->setAttribute(Qt::WA_StyledBackground);
    auto *column = new QVBoxLayout(m_card);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    auto *inputRow = new QWidget(this);
    inputRow->setObjectName("searchPaletteInputRow");
    auto *inputLayout = new QHBoxLayout(inputRow);
    inputLayout->setContentsMargins(12, 0, 10, 0);
    inputLayout->setSpacing(8);
    auto *icon = label({}, "searchPaletteIcon", inputRow);
    icon->setFixedSize(15, 15);
    icon->setPixmap(Theme::coloredIcon("search", QColor(Theme::textSecondary()), 15).pixmap(15, 15));
    m_input = new QLineEdit(inputRow);
    m_input->setObjectName("searchPaletteInput");
    m_input->setPlaceholderText(tr("Search chats, models, adapters, runs, blueprints…"));
    m_input->setAccessibleName(tr("Search everything"));
    m_input->installEventFilter(this);
    inputLayout->addWidget(icon);
    inputLayout->addWidget(m_input, 1);
    inputLayout->addWidget(UiKit::keycap(tr("Ctrl K"), inputRow), 0, Qt::AlignVCenter);
    inputRow->setFixedHeight(32);
    m_inputLine = new QHBoxLayout;
    m_inputLine->addWidget(inputRow);
    m_inputLine->addStretch(1);
    outer->addLayout(m_inputLine);
    outer->addWidget(m_card, 1);

    auto *chips = new QWidget(this);
    chips->setObjectName("searchPaletteKinds");
    auto *chipLayout = new QHBoxLayout(chips);
    chipLayout->setContentsMargins(12, 8, 12, 8);
    chipLayout->setSpacing(2);
    m_kinds = new QButtonGroup(this);
    m_kinds->setExclusive(true);
    QStringList ids{QString()};
    for (const auto &kind : kinds()) if (!kind.chip.isEmpty()) ids << kind.id;
    for (int i = 0; i < ids.size(); ++i) {
        auto *chip = new QPushButton(ids[i].isEmpty() ? tr("All") : kindOf(ids[i]).chip, chips);
        chip->setObjectName("searchPaletteKind");
        chip->setCheckable(true);
        chip->setFocusPolicy(Qt::NoFocus);
        chip->setProperty("kind", ids[i]);
        chip->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        chip->setChecked(i == 0);
        m_kinds->addButton(chip, i);
        chipLayout->addWidget(chip);
    }
    chipLayout->addStretch(1);
    connect(m_kinds, &QButtonGroup::idClicked, this, [this](int id) {
        m_kind = m_kinds->button(id)->property("kind").toString();
        render();
        m_input->setFocus();
    });
    column->addWidget(chips);

    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName("searchPaletteScroll");
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setFocusPolicy(Qt::NoFocus);
    m_results = new QWidget;
    m_results->setObjectName("searchPaletteResults");
    m_resultsLayout = new QVBoxLayout(m_results);
    m_resultsLayout->setContentsMargins(6, 6, 6, 6);
    m_resultsLayout->setSpacing(0);
    m_scroll->setWidget(m_results);
    column->addWidget(m_scroll, 1);

    m_empty = label({}, "searchPaletteEmpty", this);
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setFixedHeight(56);
    column->addWidget(m_empty);

    auto *footer = new QWidget(this);
    footer->setObjectName("searchPaletteFooter");
    auto *footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(14, 8, 14, 8);
    footerLayout->setSpacing(16);
    const QList<QPair<QString, QString>> hints = {
        {"↑↓", tr("move")}, {"Enter", tr("open")}, {"Tab", tr("filter by kind")}, {">", tr("commands only")}};
    auto addHint = [&](const QString &key, const QString &what) {
        auto *hint = new QWidget(footer);
        auto *row = new QHBoxLayout(hint);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(5);
        row->addWidget(label(key, "searchPaletteKey", hint));
        row->addWidget(label(what, "searchPaletteHint", hint));
        footerLayout->addWidget(hint);
    };
    for (const auto &hint : hints) addHint(hint.first, hint.second);
    footerLayout->addStretch(1);
    addHint("Esc", tr("close"));
    column->addWidget(footer);

    connect(m_input, &QLineEdit::textChanged, this, [this] { render(); });
    render();
}

QString SearchPalette::text() const { return m_input->text(); }

void SearchPalette::open() {
    if (!parentWidget()) return;
    QWidget *focus = QApplication::focusWidget();
    if (!isVisible()) m_returnFocus = (focus && !isAncestorOf(focus)) ? focus : m_anchor.data();
    emit aboutToOpen();
    m_input->selectAll();
    render();
    place();
    show();
    raise();
    if (auto *field = qobject_cast<SearchField *>(m_anchor.data())) field->setOpen(true);
    qApp->installEventFilter(this);
    m_input->setFocus(Qt::PopupFocusReason);
}

void SearchPalette::close() {
    if (!isVisible()) return;
    qApp->removeEventFilter(this);
    hide();
    if (auto *field = qobject_cast<SearchField *>(m_anchor.data())) field->setOpen(false);
    if (m_returnFocus) m_returnFocus->setFocus(Qt::PopupFocusReason);
}

void SearchPalette::refresh() { if (isVisible()) render(); }

void SearchPalette::place() {
    QWidget *window = parentWidget();
    if (!window) return;
    // The input row covers the field exactly; the card starts kCardGap below it, centred on the field, and is at least
    // kWidth wide (kept inside the window).
    const QSize fieldSize = m_anchor ? m_anchor->size() : QSize(kWidth, 32);
    const QPoint field = m_anchor ? m_anchor->mapTo(window, QPoint(0, 0)) : QPoint(8, 0);
    const int width = qMin(qMax(kWidth, fieldSize.width()), window->width() - 16);
    setFixedWidth(width);
    const int centred = field.x() + (fieldSize.width() - width) / 2;
    const QPoint at(qBound(8, centred, qMax(8, window->width() - width - 8)), qMax(0, field.y()));
    m_inputLine->setContentsMargins(qMax(0, field.x() - at.x()), 0, 0, 0);
    auto *inputRow = findChild<QWidget *>("searchPaletteInputRow");
    inputRow->setFixedSize(qMin(fieldSize.width(), width), fieldSize.height());
    // Heights are added up from the parts (sizeHint of freshly built rows is not settled yet).
    QWidget *kindsRow = findChild<QWidget *>("searchPaletteKinds");
    QWidget *footer = findChild<QWidget *>("searchPaletteFooter");
    const int kindsHeight = kindsRow->sizeHint().height();
    const int fixed = fieldSize.height() + kCardGap + kindsHeight + footer->sizeHint().height() + 2;
    int wanted = 12;
    for (auto *heading : m_results->findChildren<QLabel *>("searchPaletteGroup", Qt::FindDirectChildrenOnly))
        if (!m_rows.isEmpty()) wanted += heading->sizeHint().height();
    wanted += int(m_rows.size()) * kRowHeight;
    const int room = qMax(kRowHeight * 3, window->height() - at.y() - fixed - 24);
    m_scroll->setVisible(!m_hits.isEmpty());
    kindsRow->setFixedHeight(kindsHeight);
    footer->setFixedHeight(footer->sizeHint().height());
    setFixedHeight(fixed + (m_hits.isEmpty() ? m_empty->height() : qMin(wanted, room)));
    move(at);
    // Only the input row and the card take clicks; the title bar beside the field stays usable.
    layout()->activate();
    setMask(QRegion(inputRow->geometry()) + QRegion(m_card->geometry().adjusted(0, 0, 1, 1)));
}

void SearchPalette::render() {
    m_rows.clear();
    while (auto *item = m_resultsLayout->takeAt(0)) {
        if (QWidget *old = item->widget()) {   // out of the tree now, deleted once its events are done
            old->hide();
            old->setParent(nullptr);
            old->deleteLater();
        }
        delete item;
    }
    const QString query = m_input->text();
    const bool commandsOnly = query.trimmed().startsWith('>');
    m_hits = m_index ? m_index->query(query, m_kind, m_kind.isEmpty() && !commandsOnly ? 5 : 50) : QList<SearchHit>{};
    QString needle = query.trimmed();
    if (needle.startsWith('>')) needle = needle.mid(1).trimmed();

    QString group;
    for (int i = 0; i < m_hits.size(); ++i) {
        const SearchHit &hit = m_hits[i];
        const Kind kind = kindOf(hit.item.kind);
        if (hit.item.kind != group) {
            group = hit.item.kind;
            auto *heading = label(kind.heading, "searchPaletteGroup", m_results);
            UiKit::makeEyebrow(heading);
            heading->setContentsMargins(10, i == 0 ? 4 : 10, 10, 4);
            m_resultsLayout->addWidget(heading);
        }
        auto *row = new QPushButton(m_results);
        row->setObjectName("searchPaletteRow");
        row->setFocusPolicy(Qt::NoFocus);
        row->setProperty("kind", hit.item.kind);
        row->setAccessibleName(kind.label + ": " + hit.item.title);
        row->setToolTip(hit.item.title);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(10, 0, 10, 0);
        layout->setSpacing(10);
        auto *icon = label({}, "searchPaletteRowIcon", row);
        icon->setFixedSize(22, 22);
        icon->setAlignment(Qt::AlignCenter);
        icon->setPixmap(Theme::coloredIcon(kind.icon, QColor(Theme::textSecondary()), 14).pixmap(14, 14));
        icon->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(icon);
        // SP4: the title, then its meta or the quoted snippet right after it; the kind at the far right.
        layout->addWidget(new TitleLabel(hit, row));
        const QString meta = hit.inBody ? SearchItems::snippet(hit.item.body, needle) : hit.item.meta;
        layout->addWidget(new MetaLabel(meta, row));
        layout->addStretch(1);
        auto *right = label(kind.label, "searchPaletteKindLabel", row);
        right->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(right);
        connect(row, &QPushButton::clicked, this, [this, i] { choose(i); });
        row->installEventFilter(this);
        m_resultsLayout->addWidget(row);
        m_rows << row;
    }
    m_resultsLayout->addStretch(1);
    if (m_hits.isEmpty()) {
        m_empty->setText(needle.isEmpty() && !query.trimmed().startsWith('>')
                             ? tr("Type to search, or > for commands")
                             : tr("Nothing matches “%1”").arg(needle));
    }
    m_empty->setVisible(m_hits.isEmpty());
    m_current = -1;
    setCurrent(m_hits.isEmpty() ? -1 : 0);
    if (isVisible()) place();
}

void SearchPalette::setCurrent(int row) {
    if (m_current >= 0 && m_current < m_rows.size()) {
        m_rows[m_current]->setProperty("current", false);
        m_rows[m_current]->style()->unpolish(m_rows[m_current]);
        m_rows[m_current]->style()->polish(m_rows[m_current]);
    }
    m_current = row;
    if (row < 0 || row >= m_rows.size()) return;
    auto *current = m_rows[row];
    current->setProperty("current", true);
    current->style()->unpolish(current);
    current->style()->polish(current);
    m_scroll->ensureWidgetVisible(current, 0, row == 0 ? 40 : 4);
}

void SearchPalette::choose(int row) {
    if (row < 0 || row >= m_hits.size()) return;
    const SearchItem item = m_hits[row].item;
    close();
    emit chosen(item);
}

void SearchPalette::stepKind(int step) {
    const int count = m_kinds->buttons().size();
    const int next = (m_kinds->checkedId() + step + count) % count;
    m_kinds->button(next)->setChecked(true);
    m_kind = m_kinds->button(next)->property("kind").toString();
    render();
}

bool SearchPalette::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        switch (key->key()) {
        case Qt::Key_Down: if (!m_rows.isEmpty()) setCurrent((m_current + 1) % m_rows.size()); return true;
        case Qt::Key_Up: if (!m_rows.isEmpty()) setCurrent((m_current - 1 + m_rows.size()) % m_rows.size()); return true;
        case Qt::Key_Return:
        case Qt::Key_Enter: choose(m_current); return true;
        case Qt::Key_Escape: close(); return true;
        case Qt::Key_Tab: stepKind(1); return true;
        case Qt::Key_Backtab: stepKind(-1); return true;
        default: break;
        }
    }
    if (event->type() == QEvent::Enter) {
        const int row = m_rows.indexOf(qobject_cast<QPushButton *>(watched));
        if (row >= 0) setCurrent(row);
    }
    // A click anywhere outside closes it (the field itself reopens it).
    if (event->type() == QEvent::MouseButtonPress && isVisible()) {
        auto *widget = qobject_cast<QWidget *>(watched);
        if (widget && widget->isWindow() == false && !isAncestorOf(widget) && widget != this) {
            const QPoint global = static_cast<QMouseEvent *>(event)->globalPosition().toPoint();
            if (!rect().contains(mapFromGlobal(global))) {
                qApp->removeEventFilter(this);
                hide();   // focus follows the click, so it is not handed back
                if (auto *field = qobject_cast<SearchField *>(m_anchor.data())) field->setOpen(false);
            }
        }
    }
    return QFrame::eventFilter(watched, event);
}

void SearchPalette::changeEvent(QEvent *event) {
    QFrame::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && isVisible()) render();
}
