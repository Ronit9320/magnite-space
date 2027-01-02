#include "panels/librarypanel.h"

#include "backend_client.h"
#include "dataset_downloads.h"
#include "linkedlabel.h"
#include "panels/adapterdialogs.h"
#include "panels/devicefilesview.h"
#include "panels/modelcard.h"
#include "panels/modelspanel.h"
#include "modelfacts.h"
#include "widgets/panelresizer.h"
#include "widgets/chathistorylist.h"
#include "widgets/progressbar.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/uikit.h"
#include "widgets/busydots.h"
#include "widgets/button.h"
#include "widgets/clicksurface.h"
#include "widgets/confirmation.h"
#include "widgets/edgescrollbar.h"
#include "widgets/librarydialog.h"

#include <algorithm>
#include <utility>
#include <QDateTime>
#include <QDesktopServices>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QAction>
#include <QGridLayout>
#include <QFrame>
#include <QMenu>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMouseEvent>
#include <QPersistentModelIndex>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {
constexpr int kIdRole = Qt::UserRole;
constexpr int kLineRole = Qt::UserRole + 1;
constexpr int kToneRole = Qt::UserRole + 2;
constexpr int kLinkRole = Qt::UserRole + 3;    // item list: the name opens a page
constexpr int kNameRole = Qt::UserRole + 1;    // section list: the section's name
constexpr int kCountRole = Qt::UserRole + 2;   // section list: how many items it has
constexpr int kDetailWidth = 288;

// hint follows the item count in the list header ("6 on this computer").
struct SectionInfo { QString name, hint, action; QStringList columns; };
const QHash<QString, SectionInfo> &sectionInfo() {
    static const QHash<QString, SectionInfo> info{
        {"models", {"Models", "on this computer", "Import…", {"Model", "Format", "Size", "Last used", "Status"}}},
        {"adapters", {"Adapters", "trained or added", "Import…", {"Adapter", "Base model", "Rank", "Size", "Status"}}},
        {"datasets", {"Datasets", "for training runs", "Import…", {"Dataset", "Format", "Rows", "Size", "Status"}}},
        {"knowledge", {"Knowledge", "chats can quote", "Add files…", {"Source", "Type", "Passages", "Added", "Status"}}},
        {"other", {"From other tools", "kept by other apps", "Scan again", {"Item", "Found in", "Size", "Kind", "Status"}}}};
    return info;
}

QColor toneColor(const QString &tone) {
    if (tone == "ok") return QColor(Theme::statusSuccess());
    if (tone == "warn") return QColor(Theme::statusWarning());
    if (tone == "error") return QColor(Theme::statusError());
    return QColor(Theme::textMuted());
}

QLabel *text(const QString &value, const char *name, QWidget *parent, bool wrap = true) {
    auto *label = new QLabel(value, parent);
    label->setObjectName(name);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(wrap);
    return label;
}

QString bytesText(qint64 bytes) { return bytes > 0 ? ModelCard::formatBytes(bytes) : QString("—"); }
QString kbText(double kb) { return kb > 0 ? ModelCard::formatBytes(qint64(kb * 1024)) : QString("—"); }
QString dateOrDash(const QString &iso) { return iso.isEmpty() ? QString("—") : displayDate(iso); }
QString lastSegment(const QString &ref) { return ref.section('/', -1); }
bool fileExists(const QString &path) { return !path.isEmpty() && QFileInfo::exists(path); }
QString detailOf(const QJsonDocument &doc, int status) {
    const auto detail = doc.object().value("detail");
    return detail.isString() ? detail.toString() : QString("HTTP %1").arg(status);
}

// Section list rows: the name on the left, its count on the right.
class SectionDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        return {QStyledItemDelegate::sizeHint(option, index).width(), option.fontMetrics.height() + 16};
    }
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);
        opt.text.clear();
        opt.widget->style()->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);
        const QRect area = opt.rect.adjusted(10, 0, -10, 0);
        const bool selected = opt.state & QStyle::State_Selected;
        const QString count = QString::number(index.data(kCountRole).toInt());
        painter->save();
        painter->setFont(opt.font);
        painter->setPen(QColor(Theme::textMuted()));
        painter->drawText(area, Qt::AlignVCenter | Qt::AlignRight, count);
        const int countWidth = opt.fontMetrics.horizontalAdvance(count) + 10;
        painter->setPen(QColor(selected ? Theme::textPrimary() : Theme::textSecondary()));
        painter->drawText(area.adjusted(0, 0, -countWidth, 0), Qt::AlignVCenter | Qt::AlignLeft,
                          opt.fontMetrics.elidedText(index.data(kNameRole).toString(), Qt::ElideRight, area.width() - countWidth));
        painter->restore();
    }
};

// Item list: the name over its second line in the first column, a toned dot before the status. A name
// that opens a page is underlined under the pointer.
class ItemDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    // The item whose name is at this point of the list's viewport, when that name opens a page.
    static QModelIndex linkAt(const QTreeWidget *list, const QPoint &at) {
        const QModelIndex index = list->indexAt(at);
        if (index.column() != 0 || !index.data(kLinkRole).toBool()) return {};
        return nameRect(list->visualRect(index), list->fontMetrics(), index).contains(at) ? index : QModelIndex();
    }
    // Returns whether the underlined name changed.
    bool setHovered(const QModelIndex &index) {
        if (m_hovered == index) return false;
        m_hovered = index;
        return true;
    }
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        return {QStyledItemDelegate::sizeHint(option, index).width(), option.fontMetrics.height() * 2 + 20};
    }
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);
        const QString value = opt.text;
        opt.text.clear();
        opt.widget->style()->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);
        const QRect area = opt.rect.adjusted(index.column() == 0 ? 18 : 8, 0, -8, 0);
        const QFontMetrics &metrics = opt.fontMetrics;
        painter->save();
        painter->setFont(opt.font);
        if (index.column() == 0) {
            const int line = metrics.height();
            const QString second = index.data(kLineRole).toString();
            const int top = nameRect(opt.rect, metrics, index).top();
            if (m_hovered == index) {
                QFont underlined(opt.font);
                underlined.setUnderline(true);
                painter->setFont(underlined);
            }
            painter->setPen(QColor(Theme::textPrimary()));
            painter->drawText(QRect(area.left(), top, area.width(), line), Qt::AlignLeft | Qt::AlignVCenter,
                              metrics.elidedText(value, Qt::ElideRight, area.width()));
            painter->setFont(opt.font);
            painter->setPen(QColor(Theme::textMuted()));
            painter->drawText(QRect(area.left(), top + line + 2, area.width(), line), Qt::AlignLeft | Qt::AlignVCenter,
                              metrics.elidedText(second, Qt::ElideRight, area.width()));
            if (opt.state & QStyle::State_Selected) {
                // L8: the selected row's accent edge.
                painter->fillRect(QRect(opt.rect.left(), opt.rect.top(), 3, opt.rect.height()), QColor(Theme::accentPrimary()));
            }
        } else if (index.column() == 4) {
            // L9: the status at the right edge in its tone; neutral values muted.
            const QString tone = index.data(kToneRole).toString();
            painter->setPen(tone.isEmpty() ? QColor(Theme::textMuted()) : tone == "accent" ? QColor(Theme::accentLabel()) : toneColor(tone));
            painter->drawText(opt.rect.adjusted(8, 0, -18, 0), Qt::AlignRight | Qt::AlignVCenter,
                              metrics.elidedText(value, Qt::ElideRight, opt.rect.width() - 26));
        } else {
            painter->setPen(QColor(Theme::textSecondary()));
            painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter, metrics.elidedText(value, Qt::ElideRight, area.width()));
        }
        painter->restore();
    }

private:
    // Where a cell of the first column draws its name.
    static QRect nameRect(const QRect &cell, const QFontMetrics &metrics, const QModelIndex &index) {
        const QRect area = cell.adjusted(18, 0, -8, 0);
        const int line = metrics.height();
        // A name with no second line sits in the middle, level with the other columns.
        const bool alone = index.data(kLineRole).toString().isEmpty();
        const int top = alone ? area.center().y() - line / 2 : area.center().y() - line - 1;
        return {area.left(), top, qMin(area.width(), metrics.horizontalAdvance(index.data().toString())), line};
    }
    QPersistentModelIndex m_hovered;
};

const QHash<QString, QString> kLeftoverKinds = {
    {"unfinished", "Unfinished download"}, {"no_weights", "Details only, no model weights"},
    {"unused_file", "File no model uses"}, {"original_weights", "Duplicate original/ weights"},
    {"unfinished_dataset", "Unfinished dataset download"}};

// Long ids and paths wrap at their separators instead of widening the detail pane.
QString breakable(QString value) {
    static const QRegularExpression separators("([/\\\\_.\\-])");
    value.replace(separators, "\\1" + QString(QChar(0x200B)));
    // A long run with no separator (a snapshot hash) may still break, every 8 characters.
    static const QRegularExpression longRun("[^\\s\\x{200B}]{16,}");
    QString out;
    qsizetype from = 0;
    for (auto it = longRun.globalMatch(value); it.hasNext();) {
        const auto match = it.next();
        out += value.mid(from, match.capturedStart() - from);
        const QString run = match.captured();
        for (qsizetype i = 0; i < run.size(); i += 8) out += (i ? QString(QChar(0x200B)) : QString()) + run.mid(i, 8);
        from = match.capturedEnd();
    }
    return out + value.mid(from);
}

// The list header's Filter: 200px when there is room, down to its 110px minimum when there is not.
class FilterField : public QLineEdit {
public:
    using QLineEdit::QLineEdit;
    QSize sizeHint() const override { return {200, QLineEdit::sizeHint().height()}; }
};

QString pageHint(bool run) { return run ? QString("Open its training run") : QString("Open its page in Discover"); }

QString capitalized(const QString &value) { return value.isEmpty() ? value : value.left(1).toUpper() + value.mid(1); }
}  // namespace

const QStringList &LibraryPanel::sectionKeys() {
    static const QStringList keys{"models", "adapters", "datasets", "knowledge", "other"};
    return keys;
}

LibraryPanel::LibraryPanel(ModelsPanel *models, QWidget *parent)
    : BasePanel("Library", parent, true), m_models(models) {
    m_organization = QJsonDocument::fromJson(QSettings().value("library/organization").toByteArray()).object();
    // ModelsPanel and the scan view are this panel's data sources; neither is shown here. ModelsPanel is
    // owned but not a child, so its never-laid-out card grid is not part of this panel.
    m_models->setParent(nullptr);
    m_models->hide();
    m_scan = new DeviceFilesView(nullptr, this);
    m_scan->hide();

    // Three panes split by full-height divider lines (L2): sections | items | the selected item.
    embedInWorkspace();
    auto *root = new QHBoxLayout;
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    contentLayout()->addLayout(root, 1);

    // Left: the sections, and the storage card pinned at the bottom.
    auto *side = new QWidget(this);
    side->setObjectName("librarySide");
    new PanelResizer(side, Qt::RightEdge, "librarySections", {184, 160, 300, 380});
    auto *sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(10, 10, 10, 12);
    sideLayout->setSpacing(8);
    m_sections = new QListWidget(side);
    m_sections->setObjectName("librarySections");
    m_sections->setAccessibleName("Library sections");
    m_sections->setItemDelegate(new SectionDelegate(m_sections));
    m_sections->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sections->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    for (const auto &key : sectionKeys()) {
        auto *item = new QListWidgetItem(m_sections);
        item->setData(kNameRole, sectionInfo()[key].name);
        item->setData(kCountRole, 0);
        item->setData(kIdRole, key);
        item->setText(sectionInfo()[key].name);   // read by screen readers; the delegate paints it
    }
    fitSections();
    sideLayout->addWidget(m_sections);
    // The section's main action. In the app the Models header shows it (headerAction()); a Library on
    // its own keeps it under the sections.
    m_action = new Button(side);
    m_action->setObjectName("libraryAction");
    sideLayout->addWidget(m_action);
    sideLayout->addStretch(1);
    m_storageCard = new QFrame(side);
    m_storageCard->setObjectName("libraryStorage");
    auto *storage = new QVBoxLayout(m_storageCard);
    storage->setContentsMargins(12, 10, 12, 10);
    storage->setSpacing(6);
    storage->addWidget(text("Storage", "libraryStorageTitle", m_storageCard, false));
    m_storageBar = new ProgressBar(m_storageCard);
    m_storageBar->setObjectName("libraryStorageBar");
    m_storageBar->setTextVisible(false);
    m_storageBar->setFixedHeight(4);
    m_storageBar->setRange(0, 1000);
    m_storageBar->setProperty("raisedTrack", true);
    m_storageBar->setProperty("neutral", true);
    m_storageBar->hide();   // until /system/storage answers
    storage->addWidget(m_storageBar);
    m_storage = text({}, "libraryStorageUse", m_storageCard);
    storage->addWidget(m_storage);
    m_storageFolder = text({}, "libraryStorageFolder", m_storageCard, false);
    m_storageFolder->hide();
    storage->addWidget(m_storageFolder);
    m_storageCard->hide();
    ClickSurface::install(m_storageCard, [this] { emit storageSettingsRequested(); });
    sideLayout->addWidget(m_storageCard);
    root->addWidget(side);
    root->addWidget(UiKit::hairline(Qt::Vertical, this));

    // Centre: "Models  6 on this computer" and a compact Filter on one line, a divider, then the items.
    auto *centreWidget = new QWidget(this);
    centreWidget->setObjectName("libraryCentre");
    auto *centre = new QVBoxLayout(centreWidget);
    centre->setContentsMargins(0, 0, 0, 0);
    centre->setSpacing(0);
    auto *headerWidget = new QWidget(centreWidget);
    headerWidget->setObjectName("libraryListHeader");
    auto *header = new QHBoxLayout(headerWidget);
    header->setContentsMargins(18, 10, 18, 10);
    header->setSpacing(10);
    m_title = text({}, "libraryListTitle", headerWidget, false);
    m_hint = text({}, "libraryListCount", headerWidget, false);
    // The count gives way first (it hides when the row is too narrow); Filter shrinks to 110px.
    m_hint->setMinimumWidth(1);
    header->addWidget(m_title);
    header->addWidget(m_hint);
    header->addStretch(1);
    m_search = new FilterField(headerWidget);
    m_search->setObjectName("librarySearch");
    m_search->setClearButtonEnabled(true);
    m_search->setPlaceholderText("Filter");
    m_search->setMinimumWidth(110);
    m_search->setMaximumWidth(200);
    m_search->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_search->addAction(Theme::coloredIcon("search", QColor(Theme::textMuted()), 14), QLineEdit::LeadingPosition);
    header->addWidget(m_search);
    headerWidget->installEventFilter(this);
    centre->addWidget(headerWidget);
    centre->addWidget(UiKit::hairline(Qt::Horizontal, centreWidget));
    m_statusLine = text({}, "hubMeta", centreWidget);
    m_statusLine->setObjectName("libraryStatus");
    m_statusLine->setContentsMargins(18, 6, 18, 0);
    m_statusLine->hide();
    centre->addWidget(m_statusLine);
    m_busy = new BusyMessage(centreWidget);
    m_busy->setObjectName("libraryBusy");
    m_busy->setContentsMargins(18, 6, 18, 0);
    centre->addWidget(m_busy);
    m_list = new QTreeWidget(centreWidget);
    m_list->setObjectName("libraryList");
    m_list->setColumnCount(5);
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setItemDelegate(new ItemDelegate(m_list));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setIndentation(0);
    UiKit::eyebrowHeader(m_list->header());
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int column = 1; column < 5; ++column) {
        m_list->header()->setSectionResizeMode(column, QHeaderView::Fixed);
        m_list->setColumnWidth(column, column == 1 ? 112 : column == 4 ? 108 : 80);
    }
    m_list->headerItem()->setTextAlignment(4, Qt::AlignRight | Qt::AlignVCenter);
    EdgeScrollBar::attach(m_list);
    m_list->installEventFilter(this);
    m_list->viewport()->setMouseTracking(true);
    m_list->viewport()->installEventFilter(this);
    centre->addWidget(m_list, 1);
    m_empty = text({}, "hubMeta", centreWidget);
    m_empty->setObjectName("libraryEmpty");
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->hide();
    centre->addWidget(m_empty, 1);
    root->addWidget(centreWidget, 1);
    m_detailRule = UiKit::hairline(Qt::Vertical, this);
    root->addWidget(m_detailRule);

    // Right: the selected item. Title, id, chips, then its actions (main, second, ⋯), then key/value rows.
    auto *detailScroll = new QScrollArea(this);
    detailScroll->setObjectName("libraryDetailScroll");
    detailScroll->setFrameShape(QFrame::NoFrame);
    detailScroll->setWidgetResizable(true);
    detailScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *detailResizer = new PanelResizer(detailScroll, Qt::LeftEdge, "libraryDetail", {kDetailWidth, 260, 520, 380});
    detailResizer->onChanged([this](int) { layoutActions(); });
    m_detail = new QWidget;
    m_detail->setObjectName("libraryDetail");
    auto *detail = new QVBoxLayout(m_detail);
    detail->setContentsMargins(18, 16, 18, 16);
    detail->setSpacing(8);
    m_detailName = text({}, "libraryDetailTitle", m_detail);
    ClickSurface::install(m_detailName, [this] { openPage(); });   // does nothing for a plain name
    m_detailLine = text({}, "libraryDetailLine", m_detail);
    detail->addWidget(m_detailName);
    detail->addWidget(m_detailLine);
    m_chips = new QHBoxLayout;
    m_chips->setSpacing(6);
    detail->addSpacing(4);
    detail->addLayout(m_chips);
    detail->addSpacing(6);
    m_actions = new QGridLayout;
    m_actions->setHorizontalSpacing(8);
    m_actions->setVerticalSpacing(8);
    m_primary = new Button(m_detail);
    m_primary->setObjectName("libraryPrimary");
    m_primary->setProperty("primary", true);
    m_secondary = new Button(m_detail);
    m_secondary->setObjectName("librarySecondary");
    m_more = new Button(m_detail);
    m_more->setObjectName("libraryMore");
    m_more->setProperty("themeIcon", "ellipsis");
    m_more->setIcon(Theme::coloredIcon("ellipsis", QColor(Theme::textSecondary()), 16));
    m_more->setIconSize(QSize(16, 16));
    m_more->setToolTip("More actions");
    m_more->setAccessibleName("More actions");
    m_moreMenu = new QMenu(m_more);
    m_moreMenu->setObjectName("libraryMoreMenu");
    m_more->setMenu(m_moreMenu);
    detail->addLayout(m_actions);
    layoutActions();
    // The ⋯ menu: each section shows the entries that apply (L11).
    const auto entry = [this](const char *name, const QString &label, const QString &icon) {
        auto *action = m_moreMenu->addAction(Theme::coloredIcon(icon, QColor(Theme::textSecondary()), 16), label);
        action->setObjectName(name);
        action->setProperty("themeIcon", icon);
        return action;
    };
    m_discoverLink = entry("libraryDiscoverLink", "View in Discover", "search");
    m_showFolder = entry("libraryShowFolder", "Show in folder", "folder");
    m_findBase = entry("libraryFindBase", "Find base model", "layers");
    m_export = entry("libraryExport", "Export…", "download");
    m_pin = entry("libraryPin", "Pin", "pin");
    m_moreMenu->addSeparator();
    m_delete = entry("libraryDelete", "Delete", "trash");
    m_facts = new QVBoxLayout;
    m_facts->setSpacing(0);
    detail->addSpacing(10);
    detail->addLayout(m_facts);
    m_note = text({}, "libraryNote", m_detail);
    detail->addSpacing(8);
    detail->addWidget(m_note);
    detail->addStretch(1);
    detailScroll->setWidget(m_detail);
    detailScroll->hide();   // until an item is selected
    m_detailRule->hide();
    m_detailScroll = detailScroll;
    root->addWidget(detailScroll);

    connect(m_sections, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < sectionKeys().size() && sectionKeys()[row] != m_section) showSection(sectionKeys()[row]);
    });
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (!item) return;
        m_selected[m_section] = item->data(0, kIdRole).toString();
        renderDetail();
    });
    connect(m_search, &QLineEdit::textChanged, this, &LibraryPanel::renderList);
    connect(m_action, &QPushButton::clicked, this, [this] {
        if (m_section == "models") m_models->importModel();
        else if (m_section == "adapters") importAdapter();
        else if (m_section == "datasets") emit importDatasetRequested();
        else if (m_section == "knowledge") {
            const auto files = QFileDialog::getOpenFileNames(this, "Add files to Knowledge", {},
                "Documents (*.md *.markdown *.txt *.pdf *.html *.htm);;All files (*)");
            addKnowledgeFiles(files);
        } else if (m_section == "other") m_scan->scan(true);
    });
    connect(m_primary, &QPushButton::clicked, this, [this] { act(m_primary->text()); });
    connect(m_secondary, &QPushButton::clicked, this, [this] { act(m_secondary->text()); });
    connect(m_delete, &QAction::triggered, this, [this] { act("delete"); });
    connect(m_export, &QAction::triggered, this, [this] { act("Export…"); });
    connect(m_showFolder, &QAction::triggered, this, [this] { act("Show in folder"); });
    connect(m_findBase, &QAction::triggered, this, [this] {
        if (const Row *row = selectedRow()) emit openModelRequested(row->data.value("base_model").toString());
    });
    connect(m_discoverLink, &QAction::triggered, this, &LibraryPanel::openPage);
    connect(m_pin, &QAction::triggered, this, [this] {
        if (const Row *row = selectedRow(); row && !row->key.isEmpty()) togglePinned(row->key);
    });
    connect(m_models, &ModelsPanel::modelsChanged, this, [this] { setSectionData("models", m_models->localModels()); });
    connect(m_models, &ModelsPanel::statusChanged, this, [this](const QString &status, const QString &tone) {
        if (m_section == "models") setStatus(status, tone);
    });
    connect(m_scan, &DeviceFilesView::resultsChanged, this, [this] {
        const auto results = m_scan->results();
        QHash<QString, QString> places;
        for (const auto &value : results.value("places").toArray())
            places.insert(value.toObject().value("key").toString(), value.toObject().value("label").toString());
        QJsonArray items;
        const QList<QPair<QString, QString>> groups{{"linked", "linked"}, {"leftovers", "leftover"}, {"needs_setup", "needs"}};
        for (const auto &group : groups) {
            for (const auto &value : results.value(group.first).toArray()) {
                auto item = value.toObject();
                item["_group"] = group.second;
                item["_place"] = places.value(item.value("place").toString());
                items.append(item);
            }
        }
        setSectionData("other", items);
    });
    connect(m_scan, &DeviceFilesView::librariesChanged, this, &LibraryPanel::refresh);
    connect(m_scan, &DeviceFilesView::setupRequested, this, &LibraryPanel::datasetSetupRequested);

    {
        const QSignalBlocker block(m_sections);
        m_sections->setCurrentRow(0);
    }
    m_section.clear();
    showSection("models");
}

LibraryPanel::~LibraryPanel() { delete m_models; }

void LibraryPanel::setBackendClient(BackendClient *client) {
    m_client = client;
    m_scan->setClient(client);
    refresh();
}

void LibraryPanel::refresh() {
    for (const auto &section : sectionKeys()) refreshSection(section);
    refreshStorage();
}

void LibraryPanel::refreshSection(const QString &section) {
    if (!m_client || !m_client->isReady()) return;
    const QPointer<LibraryPanel> guard(this);
    if (section == "models") {
        m_models->refresh();
    } else if (section == "adapters") {
        loadActiveAdapter();
        m_client->get("/adapters", [guard](int status, const QJsonDocument &doc) {
            if (guard && status == 200) guard->setSectionData("adapters", doc.array());
        });
    } else if (section == "datasets") {
        m_client->get("/datasets", [guard](int status, const QJsonDocument &doc) {
            if (guard && status == 200) guard->setSectionData("datasets", doc.array());
        });
    } else if (section == "knowledge") {
        m_client->get("/rag/status", [guard](int status, const QJsonDocument &doc) {
            if (!guard || status != 200) return;
            guard->m_embeddingModel = doc.object().value("model").toString();
            if (guard->m_section == "knowledge") guard->renderDetail();
        });
        m_client->get("/rag/documents", [guard](int status, const QJsonDocument &doc) {
            if (guard && status == 200) guard->setSectionData("knowledge", doc.array());
        });
    } else if (section == "other") {
        m_scan->refresh();
    }
}

void LibraryPanel::loadActiveAdapter() {
    const QPointer<LibraryPanel> guard(this);
    m_client->get("/inference/status", [guard](int status, const QJsonDocument &doc) {
        if (!guard) return;
        const QString id = status == 200 ? doc.object().value("active_adapter_id").toString() : QString();
        if (id == guard->m_activeAdapter) return;
        guard->m_activeAdapter = id;
        if (guard->m_section == "adapters") guard->renderList();
    });
}

void LibraryPanel::refreshStorage() {
    if (!m_client || !m_client->isReady()) return;
    const QPointer<LibraryPanel> guard(this);
    m_client->get("/system/storage", [guard](int status, const QJsonDocument &doc) {
        if (guard && status == 200) guard->setStorage(doc.object());
    });
}

void LibraryPanel::setStorage(const QJsonObject &values) {
    // L4: what Magnite keeps (its folder and the model cache) against the free space, a bar, the folder.
    const double workspace = values.value("workspace").toObject().value("bytes").toDouble(-1);
    const double models = values.value("models").toObject().value("bytes").toDouble(-1);
    const double free = values.value("free_bytes").toDouble(-1);
    const double used = (workspace > 0 ? workspace : 0) + (models > 0 ? models : 0);
    // "21.6 GB used · 412 GB free": one decimal below 100 GB so the line fits the card.
    const auto size = [](double bytes) {
        if (bytes < 1e9) return ModelCard::formatBytes(qint64(bytes));
        const double gb = bytes / 1e9;
        return QString::number(gb, 'f', gb < 100 ? 1 : 0) + " GB";
    };
    QStringList usage;
    if (workspace >= 0 || models >= 0) usage << size(used) + " used";
    if (free >= 0) usage << size(free) + " free";
    m_storage->setText(usage.join(" · "));
    m_storage->setVisible(!usage.isEmpty());
    const bool bar = used >= 0 && free > 0;
    m_storageBar->setVisible(bar);
    if (bar) m_storageBar->setValue(qBound(used > 0 ? 8 : 0, int(1000.0 * used / (used + free)), 1000));
    const QString folder = values.value("data_directory").toString();
    m_storageFolder->setText(folder.isEmpty() ? QString() : QFontMetrics(m_storageFolder->font())
                                 .elidedText(Linked::shortPath(folder), Qt::ElideMiddle, 150));
    m_storageFolder->setToolTip(folder);
    m_storageFolder->setVisible(!folder.isEmpty());
    m_storageCard->setVisible(!usage.isEmpty() || !folder.isEmpty());
    m_storageCard->setToolTip(folder.isEmpty() ? QString("Open storage settings") : "Open storage settings\n" + folder);
}

void LibraryPanel::showSection(const QString &section, const QString &id) {
    if (!sectionKeys().contains(section)) return;
    const bool changed = section != m_section;
    m_section = section;
    if (!id.isEmpty()) m_reveal[section] = id;
    {
        const QSignalBlocker block(m_sections);
        m_sections->setCurrentRow(sectionKeys().indexOf(section));
    }
    const auto &info = sectionInfo()[section];
    m_title->setText(info.name);
    m_action->setText(info.action);
    static const QHash<QString, QString> tips{{"models", "Import a model file or folder"}, {"adapters", "Import an adapter archive"},
                                              {"datasets", "Import a dataset file"}, {"knowledge", "Add files chats can quote"},
                                              {"other", "Look for models and data other apps keep"}};
    m_action->setToolTip(tips.value(section));
    const QString iconName = section == "other" ? "refresh-cw" : section == "knowledge" ? "plus" : "folder";
    m_action->setProperty("themeIcon", iconName);
    m_action->setIcon(Theme::coloredIcon(iconName, QColor(Theme::textSecondary()), 16));
    m_search->setAccessibleName("Filter " + info.name.toLower());
    m_list->setHeaderLabels(info.columns);
    m_list->headerItem()->setTextAlignment(4, Qt::AlignRight | Qt::AlignVCenter);
    if (changed) {
        const QSignalBlocker block(m_search);
        m_search->clear();
        setStatus({});
    }
    renderList();
    if (changed || !id.isEmpty()) refreshSection(section);
}

QString LibraryPanel::selectedId() const {
    auto *item = m_list->currentItem();
    return item ? item->data(0, kIdRole).toString() : QString();
}

QWidget *LibraryPanel::headerAction() const { return m_action; }

void LibraryPanel::setSectionData(const QString &section, const QJsonArray &items) {
    m_data[section] = items;
    renderSections();
    if (section == m_section) renderList();
}

void LibraryPanel::setLoadedModel(const QString &id) {
    if (id == m_loadedModel) return;
    // L6: the backend keeps no "last used" time, so the Library records when a model was last loaded
    // (with its pins, in the stored organization record) and shows "Now" while it is loaded.
    const QString was = m_loadedModel;
    for (const QString &model : {was, id}) {
        if (model.isEmpty()) continue;
        auto items = m_organization.value("items").toObject();
        auto meta = items.value("model:" + model).toObject();
        meta["lastUsed"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        items["model:" + model] = meta;
        m_organization["items"] = items;
    }
    if (!was.isEmpty() || !id.isEmpty()) save();
    m_loadedModel = id;
    if (m_section == "models") renderList();
}

bool LibraryPanel::pinned(const QString &key) const {
    return !key.isEmpty() && m_organization.value("items").toObject().value(key).toObject().value("pinned").toBool();
}

void LibraryPanel::togglePinned(const QString &key) {
    auto items = m_organization.value("items").toObject();
    auto meta = items.value(key).toObject();
    meta["pinned"] = !meta.value("pinned").toBool();
    items[key] = meta;
    m_organization["items"] = items;
    save();
    renderList();
}

LibraryPanel::Row LibraryPanel::modelRow(const QJsonObject &model) const {
    Row row;
    row.id = model.value("id").toString();
    row.key = "model:" + row.id;
    row.data = model;
    const QString ref = model.value("ref").toString(row.id);
    const QString source = model.value("source").toString();
    const QString path = model.value("path").toString();
    const bool linked = Linked::isLinked(model);
    row.name = model.value("name").toString(row.id);
    // L7: the repo id (or only its publisher when the name already is the repo's name), or where a
    // linked model lives. Elided at the end in the list.
    const bool hubRepo = source == "huggingface" && ref.count('/') == 1;
    row.line = linked ? "Linked from " + Linked::shortPath(Linked::folderOf(model))
             : hubRepo ? (lastSegment(ref) == row.name ? ref.section('/', 0, 0) : ref)
             : source == "ollama" ? QString("Ollama")
             : source == "huggingface" ? QString("Hugging Face") : Linked::shortPath(path);
    row.path = path;
    const bool gguf = path.endsWith(".gguf", Qt::CaseInsensitive) || source == "ollama";
    const QString quant = gguf ? ModelFacts::quantLabel(path) : QString();
    row.c2 = gguf ? (quant.isEmpty() ? QString("GGUF") : "GGUF " + quant) : QString("Safetensors");
    row.c3 = ModelCard::formatSizeMb(model.value("size_mb").toDouble());
    const bool missing = model.value("missing").toBool();
    const bool loaded = !m_loadedModel.isEmpty() && (row.id == m_loadedModel || ref == m_loadedModel);
    const QDateTime used = QDateTime::fromString(m_organization.value("items").toObject().value(row.key).toObject()
                                                     .value("lastUsed").toString(), Qt::ISODate);
    const QString age = used.isValid() ? ChatHistoryList::relativeAge(used, QDateTime::currentDateTimeUtc()) : QString();
    row.c4 = loaded ? QString("Now") : age.isEmpty() ? QString("—") : age == "now" ? QString("Just now") : age + " ago";
    const bool adapterOnly = model.value("adapter_only").toBool();
    row.status = missing ? "Missing" : adapterOnly ? "Can't load" : loaded ? "Loaded" : linked ? "Linked" : "Ready";
    row.tone = missing || adapterOnly ? "error" : loaded ? "ok" : "";
    // Chips: size, context (or the architecture when the context is unknown), license.
    if (model.value("size_mb").toDouble() > 0) row.chips << row.c3;
    const int context = model.value("meta").toObject().value("context_length").toInt();
    if (context > 0) row.chips << QString("%1K context").arg(context / 1024);
    else if (!model.value("architecture").toString().isEmpty()) row.chips << model.value("architecture").toString();
    if (!model.value("license").toString().isEmpty()) row.chips << model.value("license").toString();
    if (adapterOnly) row.c2 = "Adapter";
    row.primary = adapterOnly ? QString() : loaded ? "Unload" : "Load";
    row.secondary = missing || adapterOnly ? QString() : QString("New chat");
    if (!adapterOnly) row.facts << qMakePair(QString("Engine"), gguf ? QString("llama.cpp") : QString("Transformers"));
    row.facts << qMakePair(QString("File"), path.isEmpty() ? QString("—") : QFileInfo(path).fileName());
    QStringList fits;
    for (const auto &value : m_data.value("adapters")) {
        const auto adapter = value.toObject();
        const QString base = adapter.value("base_model").toString();
        if (!base.isEmpty() && (base == row.id || base == ref)) fits << adapter.value("name").toString(adapter.value("id").toString());
    }
    if (!adapterOnly) row.facts << qMakePair(QString("Adapters that fit"), fits.isEmpty() ? QString("None yet") : fits.join(", "));
    row.facts << qMakePair(QString("Source"), linked ? QString("Linked folder") : source == "huggingface" ? QString("Hugging Face")
                                                 : source == "ollama" ? QString("Ollama") : QString("Imported"));
    const bool trainable = model.value("trainable").toBool(true);
    row.note = missing ? "Its files are gone. Put them back, or delete it here."
             : adapterOnly ? "Adapter, not a model. It changes another model and can't be loaded by itself."
             : loaded ? "Loaded for chat."
             : !trainable ? model.value("trainable_reason").toString("Can't be trained into an adapter.")
             : linked ? "Linked in place; deleting it here only removes the link." : QString();
    row.removable = true;
    if (hubRepo) {
        row.page = Page::Model;
        row.pageId = ref;
    }
    return row;
}

LibraryPanel::Row LibraryPanel::adapterRow(const QJsonObject &adapter) const {
    Row row;
    row.id = adapter.value("id").toString();
    row.key = "adapter:" + row.id;
    row.data = adapter;
    row.name = adapter.value("name").toString(row.id);
    const QString base = adapter.value("base_model").toString();
    const QString trained = adapter.value("trained_at").toString();
    const auto meta = adapter.value("meta").toObject();
    const auto hub = meta.value("hub").toObject();
    const QString hubRepo = hub.value("repo").toString();
    const bool gguf = meta.value("format").toString() == "gguf";
    const bool baseMissing = !hubRepo.isEmpty() && !meta.value("base_available").toBool(true);
    const bool needsBase = baseMissing && !meta.value("convertible").toBool(true);   // no GGUF model will do
    row.line = !hubRepo.isEmpty() ? "From Hugging Face · " + hubRepo
        : adapter.value("training_job_id").toString().isEmpty()
        ? (Linked::isLinked(adapter) ? "Linked from " + Linked::shortPath(Linked::folderOf(adapter)) : QString("Imported"))
        : "From a training run" + (trained.isEmpty() ? QString() : " · " + displayDate(trained));
    row.path = adapter.value("path").toString();
    row.c2 = base.isEmpty() ? QString("—") : lastSegment(base);
    const int rank = adapter.value("rank").toInt();
    row.c3 = rank > 0 ? QString::number(rank) : QString("—");
    row.c4 = ModelCard::formatSizeMb(adapter.value("size_mb").toDouble());
    const bool missing = adapter.value("missing").toBool();
    const bool active = !m_activeAdapter.isEmpty() && row.id == m_activeAdapter;
    row.status = missing ? "Missing" : active ? "Active" : needsBase ? "Needs base" : "Ready";
    row.tone = missing ? "error" : active ? "ok" : needsBase ? "warn" : "";
    const QString method = adapter.value("method").toString().toLower();
    row.chips << (method == "qlora" ? "QLoRA" : "LoRA");
    if (gguf) row.chips << "GGUF";
    if (rank > 0) row.chips << QString("r%1").arg(rank);
    if (adapter.value("size_mb").toDouble() > 0) row.chips << row.c4;
    row.primary = active ? "Deactivate" : "Activate";
    const QString run = adapter.value("training_job_id").toString();
    row.secondary = run.isEmpty() ? QString() : "View run";
    if (!run.isEmpty()) {
        row.page = Page::Run;
        row.pageId = run;
    } else if (!hubRepo.isEmpty()) {
        row.page = Page::Model;
        row.pageId = hubRepo;
    }
    row.facts << qMakePair(QString("Base model"), base.isEmpty() ? QString("—") : base);
    if (const QString made = hub.value("config_base").toString(); !made.isEmpty() && made.compare(base, Qt::CaseInsensitive) != 0)
        row.facts << qMakePair(QString("Made with"), made);
    row.facts << qMakePair(hubRepo.isEmpty() ? QString("Created") : QString("Downloaded"), dateOrDash(trained));
    row.facts << qMakePair(QString("Location"), row.path.isEmpty() ? QString("—") : Linked::shortPath(row.path));
    row.note = active ? "Active in Chat."
             : missing ? "Its files are gone. Put them back, or remove it here."
             : needsBase ? "Needs the original weights of " + base + ", which are not on this computer."
             : baseMissing ? "Works with GGUF models of " + lastSegment(base) + ". Its original weights are not on this computer."
             : gguf ? "Works with GGUF models of " + lastSegment(base) + "." : QString();
    row.removable = true;
    return row;
}

LibraryPanel::Row LibraryPanel::datasetRow(const QJsonObject &dataset) const {
    Row row;
    row.id = dataset.value("id").toString();
    row.key = "dataset:" + row.id;
    row.data = dataset;
    row.name = dataset.value("name").toString(row.id);
    const QString source = dataset.value("source").toString();
    row.path = Linked::datasetPath(dataset);
    const QString hubRepo = DatasetDownloads::hubRepo(source);
    if (!hubRepo.isEmpty()) {
        row.page = Page::Dataset;
        row.pageId = hubRepo;
    }
    row.line = Linked::isLinked(dataset) ? "Linked from " + Linked::shortPath(Linked::folderOf(dataset))
             : !hubRepo.isEmpty() ? "From Hugging Face · " + hubRepo
             : source.isEmpty() || source == "upload" ? QString("Imported") : Linked::shortPath(source);
    row.c2 = dataset.value("format").toString().toUpper();
    const int rows = dataset.value("rows").toInt();
    row.c3 = rows > 0 ? QLocale().toString(rows) : QString("—");
    row.c4 = kbText(dataset.value("size_kb").toDouble());
    const bool missing = dataset.value("missing").toBool();
    row.status = missing ? "Missing" : "Ready";
    row.tone = missing ? "error" : "ok";
    if (!row.c2.isEmpty()) row.chips << row.c2;
    if (rows > 0) row.chips << countOf(rows, "row");
    row.primary = "New run with this";
    row.secondary = "Preview";
    row.facts << qMakePair(QString("Added"), dateOrDash(dataset.value("created_at").toString()));
    row.facts << qMakePair(QString("Location"), row.path.isEmpty() ? QString("—") : Linked::shortPath(row.path));
    row.note = m_previews.value(row.id);
    row.removable = true;
    return row;
}

LibraryPanel::Row LibraryPanel::knowledgeRow(const QJsonObject &document) const {
    Row row;
    row.id = document.value("id").toString();
    row.key = "knowledge:" + row.id;
    row.data = document;
    row.name = document.value("name").toString(row.id);
    row.path = document.value("path").toString();
    row.line = row.path.isEmpty() ? QString("Added as text") : Linked::shortPath(row.path);
    row.c2 = document.value("kind").toString().toUpper();
    const int chunks = document.value("chunks").toInt();
    row.c3 = chunks > 0 ? QString::number(chunks) : QString("—");
    row.c4 = dateOrDash(document.value("created_at").toString());
    const bool indexing = !row.path.isEmpty() && m_indexQueue.contains(row.path);
    row.status = indexing ? "Indexing" : "Indexed";
    row.tone = indexing ? "warn" : "ok";
    if (!row.c2.isEmpty()) row.chips << row.c2;
    if (document.value("size_kb").toDouble() > 0) row.chips << kbText(document.value("size_kb").toDouble());
    row.primary = "Re-index";
    row.secondary = fileExists(row.path) ? "Show file" : QString();
    row.facts << qMakePair(QString("Passages"), row.c3);
    row.facts << qMakePair(QString("Embedding"), m_embeddingModel.isEmpty() ? QString("—") : m_embeddingModel);
    row.facts << qMakePair(QString("Location"), row.path.isEmpty() ? QString("—") : Linked::shortPath(row.path));
    row.note = "Chats with Knowledge on can quote these passages.";
    row.removable = true;
    return row;
}

QList<LibraryPanel::Row> LibraryPanel::rowsFor(const QString &section) const {
    QList<Row> rows;
    for (const auto &value : m_data.value(section)) {
        const auto item = value.toObject();
        if (section == "models") rows << modelRow(item);
        else if (section == "adapters") rows << adapterRow(item);
        else if (section == "datasets") rows << datasetRow(item);
        else if (section == "knowledge") rows << knowledgeRow(item);
        else if (section == "other") {
            Row row;
            row.data = item;
            const QString group = item.value("_group").toString();
            const QString place = item.value("_place").toString();
            row.path = item.value("path").toString();
            row.c3 = bytesText(item.value("bytes").toVariant().toLongLong());
            if (group == "linked") {
                const QString kind = capitalized(item.value("kind").toString());
                row.id = "linked:" + item.value("id").toString();
                row.name = item.value("name").toString(item.value("id").toString());
                row.line = (kind.isEmpty() ? QString("Item") : kind) + " · linked to your library";
                row.c2 = place.isEmpty() ? QString("Your folder") : place;
                row.c4 = kind.isEmpty() ? QString("—") : kind;
                const bool missing = item.value("missing").toBool();
                row.status = missing ? "Missing" : "Linked";
                row.tone = missing ? "error" : "ok";
                row.primary = "Open in Library";
                row.note = "Used where it is; nothing was copied.";
            } else if (group == "leftover") {
                row.id = "leftover:" + item.value("id").toString();
                const QString repo = item.value("repo").toString();
                row.name = repo.isEmpty() ? item.value("label").toString() : repo;
                row.line = kLeftoverKinds.value(item.value("kind").toString(), "Leftover files");
                row.c2 = "HF cache";
                row.c4 = "Leftover";
                row.status = "Leftover";
                row.tone = "warn";
                row.primary = "Delete…";
                row.note = "No model in your library uses these files. Deleting them cannot be undone.";
            } else {
                row.id = "needs:" + row.path;
                row.name = QFileInfo(row.path).fileName();
                row.line = "Dataset whose columns were not recognised";
                row.c2 = place.isEmpty() ? QString("Your folder") : place;
                row.c4 = "Dataset";
                row.status = "Needs setup";
                row.tone = "warn";
                row.primary = "Set up…";
                row.note = "Choose which columns to train on, then it joins your datasets.";
            }
            row.secondary = fileExists(row.path) ? "Show in folder" : QString();
            row.facts << qMakePair(QString("Path"), row.path.isEmpty() ? QString("—") : Linked::shortPath(row.path));
            rows << row;
        }
    }
    // Pinned items first; otherwise the backend's order.
    std::stable_sort(rows.begin(), rows.end(), [this](const Row &a, const Row &b) { return pinned(a.key) && !pinned(b.key); });
    return rows;
}

void LibraryPanel::renderSections() {
    for (int i = 0; i < m_sections->count(); ++i)
        m_sections->item(i)->setData(kCountRole, int(m_data.value(sectionKeys()[i]).size()));
    m_sections->viewport()->update();
}

void LibraryPanel::renderList() {
    const auto rows = rowsFor(m_section);
    const QString query = m_search->text().trimmed();
    m_hint->setText(QString::number(rows.size()) + " " + sectionInfo()[m_section].hint);
    fitColumns();
    QString wanted = m_reveal.value(m_section);
    bool revealFound = false;
    for (const auto &row : rows) revealFound |= row.id == wanted;
    if (revealFound) {
        m_selected[m_section] = wanted;
        m_reveal.remove(m_section);
    } else {
        wanted = m_selected.value(m_section);
    }
    QTreeWidgetItem *current = nullptr;
    {
        const QSignalBlocker block(m_list);
        m_list->clear();
        for (const auto &row : rows) {
            if (!query.isEmpty() && !(row.name + " " + row.line + " " + row.id).contains(query, Qt::CaseInsensitive)) continue;
            auto *item = new QTreeWidgetItem(m_list, QStringList{row.name, row.c2, row.c3, row.c4, row.status});
            item->setData(0, kIdRole, row.id);
            item->setData(0, kLineRole, row.line);
            item->setData(4, kToneRole, row.tone);
            QStringList tip{row.name};
            if (!row.line.isEmpty()) tip << row.line;
            if (row.id != row.name && !row.id.contains(':')) tip << row.id;
            item->setData(0, kLinkRole, row.page != Page::None);
            if (row.page != Page::None) tip << pageHint(row.page == Page::Run);
            item->setToolTip(0, tip.join("\n"));
            for (int column = 1; column < 5; ++column) item->setToolTip(column, item->text(column));
            if (row.id == wanted) current = item;
        }
        if (!current && m_list->topLevelItemCount()) current = m_list->topLevelItem(0);
        if (current) m_list->setCurrentItem(current);
    }
    if (current) m_selected[m_section] = current->data(0, kIdRole).toString();
    const bool empty = m_list->topLevelItemCount() == 0;
    m_list->setVisible(!empty);
    m_empty->setVisible(empty);
    if (empty) {
        static const QHash<QString, QString> nothing{
            {"models", "No models yet. Find one in Discover, or import a model file."},
            {"adapters", "No adapters yet. Train one in Training, or import an archive."},
            {"datasets", "No datasets yet. Import a file, or find one in Discover."},
            {"knowledge", "No sources yet. Add documents chats can quote."},
            {"other", "Nothing found from other tools. Scan again after installing one."}};
        m_empty->setText(rows.isEmpty() ? nothing.value(m_section) : "Nothing matches your search.");
    }
    renderDetail();
}

const LibraryPanel::Row *LibraryPanel::selectedRow() const {
    static Row row;   // the last lookup; rows are rebuilt from the data each time
    const QString id = selectedId();
    if (id.isEmpty()) return nullptr;
    for (const auto &candidate : rowsFor(m_section)) {
        if (candidate.id != id) continue;
        row = candidate;
        return &row;
    }
    return nullptr;
}

void LibraryPanel::renderDetail() {
    const Row *row = selectedRow();
    m_detailScroll->setVisible(row != nullptr);
    m_detailRule->setVisible(row != nullptr);
    if (!row) return;
    m_detailName->setText(breakable(row->name));
    const bool link = row->page != Page::None;
    m_detailName->setCursor(link ? Qt::PointingHandCursor : Qt::ArrowCursor);
    m_detailName->setToolTip(link ? pageHint(row->page == Page::Run) : QString());
    m_detailName->setProperty("link", link);
    m_detailName->style()->unpolish(m_detailName);
    m_detailName->style()->polish(m_detailName);
    m_detailLine->setText(breakable(row->line));
    m_detailLine->setVisible(!row->line.isEmpty());
    while (auto *item = m_chips->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    for (const auto &chip : row->chips) {
        auto *label = text(chip, "libraryChip", m_detail, false);
        label->setToolTip(chip);
        m_chips->addWidget(label);
    }
    m_chips->addStretch(1);
    m_primary->setText(row->primary);
    m_primary->setVisible(!row->primary.isEmpty());
    const bool missing = row->data.value("missing").toBool();
    const auto meta = row->data.value("meta").toObject();
    m_primary->setEnabled(!(missing && QStringList{"Load", "Activate", "New run with this"}.contains(row->primary)) &&
                          !(row->primary == "Re-index" && (row->path.isEmpty() || m_indexing)));
    m_primary->setProperty("primary", row->primary != "Delete…");
    m_primary->setProperty("destructive", row->primary == "Delete…");
    m_primary->style()->unpolish(m_primary);
    m_primary->style()->polish(m_primary);
    // "Show in folder" lives in the ⋯ menu (L11); other second actions stay beside the main one.
    const bool folderAction = row->secondary == "Show in folder";
    m_secondary->setText(folderAction ? QString() : row->secondary);
    m_secondary->setVisible(!row->secondary.isEmpty() && !folderAction);
    // The ⋯ menu: only the entries that apply to this item.
    m_discoverLink->setVisible(row->page == Page::Model || row->page == Page::Dataset);
    m_showFolder->setVisible(fileExists(row->path) && m_section != "knowledge");
    m_findBase->setVisible(m_section == "adapters" && (meta.value("linked").toBool() || meta.contains("hub")) && meta.contains("base_available") &&
                           !meta.value("base_available").toBool() && !row->data.value("base_model").toString().isEmpty());
    m_export->setVisible(m_section == "adapters" && !missing && meta.value("format").toString() != "gguf");
    const bool canPin = !row->key.isEmpty();
    m_pin->setVisible(canPin);
    if (canPin) {
        const bool on = pinned(row->key);
        m_pin->setProperty("pinned", on);
        m_pin->setText(on ? "Unpin" : "Pin");
        m_pin->setProperty("themeIcon", on ? "pin-off" : "pin");
        m_pin->setIcon(Theme::coloredIcon(on ? "pin-off" : "pin", QColor(Theme::textSecondary()), 16));
    }
    m_delete->setVisible(row->removable);
    m_delete->setText(m_section == "knowledge" || Linked::isLinked(row->data) ? "Remove" : "Delete");
    bool anyEntry = false;
    for (auto *entry : m_moreMenu->actions()) anyEntry |= !entry->isSeparator() && entry->isVisible();
    m_more->setVisible(anyEntry);
    m_more->setAccessibleName("More actions for " + row->name);
    layoutActions();
    // L10: key/value rows, values at the right, a divider under each row.
    while (auto *item = m_facts->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    for (const auto &fact : row->facts) {
        auto *line = new QWidget(m_detail);
        line->setObjectName("libraryFact");
        UiKit::setRowDivider(line);
        auto *layout = new QHBoxLayout(line);
        layout->setContentsMargins(0, 8, 0, 8);
        layout->setSpacing(12);
        auto *key = text(fact.first, "libraryFactKey", line, false);
        auto *value = text(breakable(fact.second), "libraryFactValue", line);
        value->setAlignment(Qt::AlignRight | Qt::AlignTop);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        if (fact.first == "File" || fact.first == "Location" || fact.first == "Path") value->setToolTip(row->path);
        layout->addWidget(key, 0, Qt::AlignTop);
        layout->addWidget(value, 1);
        m_facts->addWidget(line);
    }
    m_note->setText(row->note);
    m_note->setVisible(!row->note.isEmpty());
}

void LibraryPanel::act(const QString &action) {
    const Row *selected = selectedRow();
    if (!selected) return;
    const Row row = *selected;
    if (action == "Show in folder" || action == "Show file") {
        const QFileInfo info(row.path);
        QDesktopServices::openUrl(QUrl::fromLocalFile(info.isDir() ? row.path : info.absolutePath()));
        return;
    }
    if (m_section == "models") {
        if (action == "Load") emit m_models->loadRequested(row.id);
        else if (action == "New chat") emit chatRequested(row.id);
        else if (action == "Unload") emit unloadRequested();
        else if (action == "delete") m_models->deleteModel(row.id);
    } else if (m_section == "adapters") {
        if (action == "Activate" && m_client && m_client->isReady())
            AdapterDialogs::chooseModel(this, m_client, row.id, [this, id = row.id](const QString &model) { activateAdapter(id, true, model); },
                                        [this](const QString &base) { emit openModelRequested(base); });
        else if (action == "Activate" || action == "Deactivate") activateAdapter(row.id, action == "Activate");
        else if (action == "View run") emit runDetailsRequested(row.data.value("training_job_id").toString());
        else if (action == "Export…") exportAdapter(row.id);
        else if (action == "delete") deleteAdapter(row.data);
    } else if (m_section == "datasets") {
        if (action == "New run with this") emit newRunRequested(row.id);
        else if (action == "Preview") previewDataset(row.id);
        else if (action == "delete") deleteDataset(row.data);
    } else if (m_section == "knowledge") {
        if (action == "Re-index") deleteKnowledge(row.data, true);
        else if (action == "delete") deleteKnowledge(row.data, false);
    } else if (m_section == "other") {
        const QString group = row.data.value("_group").toString();
        if (group == "linked" && action == "Open in Library") {
            const QString kind = row.data.value("kind").toString();
            showSection(kind == "adapter" ? "adapters" : kind == "dataset" ? "datasets" : "models", row.data.value("id").toString());
        } else if (group == "leftover" && action == "Delete…") {
            m_scan->deleteLeftovers(row.data.value("id").toString(), row.data.value("bytes").toVariant().toLongLong(), "“" + row.name + "”");
        } else if (group == "needs" && action == "Set up…") {
            emit datasetSetupRequested(row.path);
        }
    }
}

void LibraryPanel::openPage() {
    const Row *row = selectedRow();
    if (!row) return;
    const QString id = row->pageId;
    switch (row->page) {
    case Page::Model: emit openModelRequested(id); break;
    case Page::Dataset: emit openDatasetRequested(id); break;
    case Page::Run: emit runDetailsRequested(id); break;
    case Page::None: break;
    }
}

void LibraryPanel::setStatus(const QString &status, const QString &tone) {
    m_statusLine->setText(status);
    m_statusLine->setProperty("state", tone);
    m_statusLine->style()->unpolish(m_statusLine);
    m_statusLine->style()->polish(m_statusLine);
    m_statusLine->setVisible(!status.isEmpty());
}

void LibraryPanel::activateAdapter(const QString &id, bool activate, const QString &model) {
    if (!m_client || !m_client->isReady()) return;
    setStatus(activate ? (model.isEmpty() || model == "original" ? QString("Activating adapter (loading the base model and its weights)…")
                                                              : QString("Preparing the adapter and loading the model…")) : QString("Clearing the active adapter…"));
    m_primary->setEnabled(false);
    const QPointer<LibraryPanel> guard(this);
    QJsonObject body{{"adapter_id", activate ? id : QString()}};
    if (!model.isEmpty()) body["model"] = model;
    m_client->post("/inference/adapter", body,
                   [guard](int status, const QJsonDocument &doc) {
        if (!guard) return;
        if (status != 200) {
            guard->setStatus("Could not change the adapter: " + detailOf(doc, status), "error");
            guard->renderDetail();
            return;
        }
        const auto result = doc.object();
        guard->m_activeAdapter = result.value("active_adapter_id").toString();
        guard->setStatus(guard->m_activeAdapter.isEmpty() ? QString("Adapter cleared.")
                                                          : "Active adapter: " + result.value("active_adapter").toString(), "ok");
        guard->renderList();
        emit guard->adapterActivated();
    });
}

void LibraryPanel::deleteAdapter(const QJsonObject &adapter) {
    const QString id = adapter.value("id").toString();
    if (id.isEmpty() || !m_client || !m_client->isReady()) return;
    if (Linked::isLinked(adapter)) {
        const QString folder = Linked::shortPath(Linked::folderOf(adapter));
        if (!Ui::confirmRemoval(this, "Remove adapter?", "Remove “" + id + "” from your adapters?\n\nIts folder stays in "
                                + folder + ", and later scans leave it out.", "Remove")) return;
    } else if (!Ui::confirmRemoval(this, "Delete adapter?", "Delete “" + id + "” and its local weights? "
        + (adapter.value("meta").toObject().value("format").toString() == "gguf" ? "You can download it again from Hugging Face."
                                                                                 : "Export a copy first if you want to keep it."))) {
        return;
    }
    const QPointer<LibraryPanel> guard(this);
    m_client->remove("/adapters/" + id, [guard, id](int status, const QJsonDocument &) {
        if (!guard) return;
        if (status != 204 && status != 404) {
            guard->setStatus(QString("Delete failed (HTTP %1).").arg(status), "error");
            return;
        }
        if (status == 204) emit guard->adapterActivity(id, "Removal", "Completed");
        if (guard->m_activeAdapter == id) {
            guard->m_activeAdapter.clear();
            emit guard->adapterActivated();
        }
        guard->refreshSection("adapters");
    });
}

void LibraryPanel::exportAdapter(const QString &id) {
    if (id.isEmpty() || !m_client || !m_client->isReady()) return;
    const QString destination = QFileDialog::getSaveFileName(this, "Export adapter", QFileInfo(id).fileName() + ".zip",
                                                             "Adapter archive (*.zip)");
    if (destination.isEmpty()) return;
    setStatus("Preparing the adapter archive…");
    const QPointer<LibraryPanel> guard(this);
    m_client->post(QString("/adapters/export/%1").arg(id), QJsonObject(), [guard, destination](int status, const QJsonDocument &doc) {
        if (!guard) return;
        if (status != 200) {
            guard->setStatus(QString("Export failed (HTTP %1). Your destination file was not changed.").arg(status), "error");
            return;
        }
        guard->setStatus("Saving the adapter archive…");
        guard->m_client->download(doc.object().value("download_path").toString(), destination, [guard, destination](const QString &error) {
            if (guard) guard->setStatus(error.isEmpty() ? "Adapter exported to " + destination : "Export failed: " + error,
                                        error.isEmpty() ? "ok" : "error");
        });
    });
}

void LibraryPanel::importAdapter() {
    if (!m_client || !m_client->isReady()) {
        setStatus("Connect to the local service before importing an adapter.", "error");
        return;
    }
    const auto path = Ui::chooseLibraryImport(this, "Import adapter",
        "Choose a Magnite Space adapter export. The archive includes the weights and the base model information.",
        "Magnite Space adapter (*.zip)", "zip");
    if (path.isEmpty()) return;
    setStatus("Importing adapter…");
    const QPointer<LibraryPanel> guard(this);
    m_client->post("/adapters/import", QJsonObject{{"path", path}}, [guard](int status, const QJsonDocument &doc) {
        if (!guard) return;
        if (status != 201) {
            guard->setStatus("Import failed: " + detailOf(doc, status), "error");
            return;
        }
        const QString name = doc.object().value("name").toString();
        emit guard->adapterActivity(name, "Import", "Completed");
        guard->setStatus("Imported adapter “" + name + "”.", "ok");
        guard->refreshSection("adapters");
    });
}

void LibraryPanel::deleteDataset(const QJsonObject &dataset) {
    if (!m_client || !m_client->isReady()) return;
    const QString id = dataset.value("id").toString(), name = dataset.value("name").toString(id);
    if (Linked::isLinked(dataset)) {
        if (!Ui::confirmRemoval(this, "Remove dataset",
                                QString("Remove “%1” from your datasets?\n\nThe file stays in %2, and later scans "
                                        "leave it out.").arg(name, Linked::shortPath(Linked::folderOf(dataset))), "Remove"))
            return;
    } else if (!Ui::confirmRemoval(this, "Delete dataset",
                                   QString("Delete “%1”? Runs that used it keep their results, but it can no longer be "
                                           "chosen for training. This cannot be undone.").arg(name))) {
        return;
    }
    const QPointer<LibraryPanel> guard(this);
    m_client->remove("/datasets/" + id, [guard, name](int status, const QJsonDocument &doc) {
        if (!guard) return;
        if (status != 204 && status != 200) {
            guard->setStatus("Could not delete “" + name + "”: " + detailOf(doc, status), "error");
            return;
        }
        guard->recordActivity(name, "Removal", "Completed");
        guard->refreshSection("datasets");
        emit guard->datasetsChanged();
    });
}

void LibraryPanel::previewDataset(const QString &id) {
    if (!m_client || !m_client->isReady()) return;
    const QPointer<LibraryPanel> guard(this);
    m_client->get("/datasets/" + id + "/preview?limit=2", [guard, id](int status, const QJsonDocument &doc) {
        if (!guard) return;
        QStringList lines;
        for (const auto &value : doc.object().value("rows").toArray()) {
            const auto sample = value.toObject();
            if (sample.contains("messages")) {
                for (const auto &message : sample.value("messages").toArray()) {
                    const auto entry = message.toObject();
                    const QString role = capitalized(entry.value("role").toString());
                    lines << (role.isEmpty() ? QString() : role + ": ") + entry.value("content").toString();
                }
            } else {
                lines << sample.value("text").toString(QString::fromUtf8(QJsonDocument(sample).toJson(QJsonDocument::Compact)));
            }
        }
        guard->m_previews[id] = status == 200 ? (lines.isEmpty() ? QString("The dataset has no rows.") : "First rows\n" + lines.join("\n"))
                                              : "Could not read the first rows: " + detailOf(doc, status);
        if (guard->m_section == "datasets") guard->renderDetail();
    });
}

void LibraryPanel::deleteKnowledge(const QJsonObject &document, bool reindex) {
    if (!m_client || !m_client->isReady()) return;
    const QString id = document.value("id").toString(), name = document.value("name").toString(id);
    const QString path = document.value("path").toString();
    if (reindex) {
        if (path.isEmpty() || m_indexing) return;
        if (!fileExists(path)) {
            setStatus("“" + name + "” can't be indexed again: its file is no longer at " + Linked::shortPath(path) + ".", "error");
            return;
        }
    } else if (!Ui::confirmRemoval(this, "Remove source?", "Remove “" + name + "” from Knowledge? Your original file is kept.", "Remove")) {
        return;
    }
    const QPointer<LibraryPanel> guard(this);
    m_client->remove("/rag/documents/" + id, [guard, name, path, reindex](int status, const QJsonDocument &doc) {
        if (!guard) return;
        if (status != 204 && status != 404) {
            guard->setStatus("Could not remove “" + name + "”: " + detailOf(doc, status), "error");
            return;
        }
        emit guard->knowledgeChanged();
        if (reindex) guard->addKnowledgeFiles({path});
        else guard->refreshSection("knowledge");
    });
}

void LibraryPanel::addKnowledgeFiles(const QStringList &paths) {
    for (const auto &path : paths) if (!path.isEmpty() && !m_indexQueue.contains(path)) m_indexQueue << path;
    if (!m_indexing) indexNext();
}

void LibraryPanel::indexNext() {
    if (m_indexQueue.isEmpty() || !m_client || !m_client->isReady()) {
        m_indexing = false;
        m_indexQueue.clear();
        m_busy->stop();
        if (m_section == "knowledge") renderList();
        return;
    }
    m_indexing = true;
    const QString path = m_indexQueue.first();
    const QString name = QFileInfo(path).fileName();
    m_busy->start("Indexing " + name + "…");
    if (m_section == "knowledge") renderList();
    const QPointer<LibraryPanel> guard(this);
    m_client->post("/rag/documents", QJsonObject{{"path", path}}, [guard, path, name](int status, const QJsonDocument &doc) {
        if (!guard) return;
        guard->m_indexQueue.removeAll(path);
        if (status == 201) guard->setStatus("Added “" + name + "” to Knowledge.", "ok");
        else if (status != 499) guard->setStatus("Could not index “" + name + "”: " + detailOf(doc, status), "error");
        emit guard->knowledgeChanged();
        guard->refreshSection("knowledge");
        guard->indexNext();
    });
}

void LibraryPanel::recordActivity(const QString &name, const QString &action, const QString &status,
                                  const QString &detail) {
    auto events = m_organization.value("history").toArray();
    events.prepend(QJsonObject{{"name", name}, {"action", action}, {"status", status},
                               {"detail", detail}, {"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}});
    while (events.size() > 500) events.removeLast();
    m_organization["history"] = events;
    save();
    refreshStorage();
}

QList<ActivityEntry> LibraryPanel::recentActivity(int limit) const {
    QList<ActivityEntry> entries;
    for (const auto &value : m_organization.value("history").toArray()) {
        if (entries.size() >= limit) break;
        const auto entry = value.toObject();
        entries.append({entry.value("name").toString(), entry.value("action").toString(), entry.value("status").toString(),
                        entry.value("detail").toString(),
                        QDateTime::fromString(entry.value("time").toString(), Qt::ISODate).toLocalTime()});
    }
    return entries;
}

void LibraryPanel::save() {
    // The whole record goes back as it was read: projects, folders and assignments are kept, unseen.
    QSettings().setValue("library/organization", QJsonDocument(m_organization).toJson(QJsonDocument::Compact));
    emit organizationChanged();
}

// Every section shows without scrolling: the list is as tall as its rows (each with its 1px margins).
void LibraryPanel::fitSections() {
    int height = 2 * m_sections->frameWidth() + 4;
    for (int i = 0; i < m_sections->count(); ++i) height += m_sections->sizeHintForRow(i) + 2;
    m_sections->setFixedHeight(height);
}

bool LibraryPanel::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_list->viewport()) {
        // A name is a link: underlined under the pointer, opened by a click that starts and ends on it.
        // The press still selects the row, so openPage() acts on the item that was clicked.
        const auto type = event->type();
        auto *delegate = static_cast<ItemDelegate *>(m_list->itemDelegate());
        const bool pointer = type == QEvent::MouseMove || type == QEvent::MouseButtonPress || type == QEvent::MouseButtonRelease;
        if (pointer || type == QEvent::Leave) {
            const QModelIndex link = pointer ? ItemDelegate::linkAt(m_list, static_cast<QMouseEvent *>(event)->position().toPoint()) : QModelIndex();
            if (delegate->setHovered(link)) {
                m_list->viewport()->setCursor(link.isValid() ? Qt::PointingHandCursor : Qt::ArrowCursor);
                m_list->viewport()->update();
            }
            const bool left = (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonRelease) &&
                              static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton;
            const QString id = link.data(kIdRole).toString();
            if (left && type == QEvent::MouseButtonPress) m_pressedLink = id;
            else if (left && !id.isEmpty() && std::exchange(m_pressedLink, QString()) == id && id == selectedId())
                QMetaObject::invokeMethod(this, &LibraryPanel::openPage, Qt::QueuedConnection);   // after the list has had the release
        }
    }
    if (watched == m_list && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            openPage();
            return true;
        }
    }
    if ((watched == m_list || watched == m_title->parentWidget()) && event->type() == QEvent::Resize) fitColumns();
    return BasePanel::eventFilter(watched, event);
}

void LibraryPanel::layoutActions() {
    // One row (wide main action, second action, ⋯) when it fits the pane; otherwise the main action
    // gets its own row and the others go under it.
    if (!m_actions) return;
    const int room = (m_detailScroll ? m_detailScroll->minimumWidth() : kDetailWidth) - 36;
    const int need = m_primary->sizeHint().width() + (m_secondary->isHidden() ? 0 : m_secondary->sizeHint().width() + 8) +
                     (m_more->isHidden() ? 0 : 32 + 8);
    const bool wrap = need > room;
    for (auto *button : {static_cast<QWidget *>(m_primary), static_cast<QWidget *>(m_secondary), static_cast<QWidget *>(m_more)})
        m_actions->removeWidget(button);
    if (!wrap) {
        m_actions->addWidget(m_primary, 0, 0);
        m_actions->addWidget(m_secondary, 0, 1);
        m_actions->addWidget(m_more, 0, 2);
        m_actions->setColumnStretch(0, 1);
        m_actions->setColumnStretch(2, 0);
    } else {
        m_actions->addWidget(m_primary, 0, 0, 1, 3);
        m_actions->addWidget(m_secondary, 1, 0, Qt::AlignLeft);
        m_actions->addWidget(m_more, 1, 1);
        m_actions->setColumnStretch(0, 0);
        m_actions->setColumnStretch(2, 1);
    }
}

void LibraryPanel::fitColumns() {
    // A narrow window drops the least needed columns before the name gets squeezed, and the
    // count and Filter give way before the section title.
    // The header row's width: the list is hidden while a section is empty.
    const int width = m_title->parentWidget()->width();
    m_list->setColumnHidden(3, width < 540);
    m_list->setColumnHidden(2, width < 450);
    m_list->setColumnHidden(1, width < 360);
    const int fixed = 36 + 32 + m_title->sizeHint().width();
    const int search = qBound(110, width - fixed - m_hint->sizeHint().width(), 200);
    m_search->setMaximumWidth(search);
    m_hint->setVisible(width - fixed - search >= m_hint->sizeHint().width());
}

void LibraryPanel::changeEvent(QEvent *event) {
    BasePanel::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        fitSections();
        layoutActions();
    }
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
        for (auto *entry : m_moreMenu->actions())
            if (const QString icon = entry->property("themeIcon").toString(); !icon.isEmpty())
                entry->setIcon(Theme::coloredIcon(icon, QColor(Theme::textSecondary()), 16));
        m_sections->viewport()->update();
        m_list->viewport()->update();
    }
}
