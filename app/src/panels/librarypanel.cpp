#include "panels/librarypanel.h"

#include "backend_client.h"
#include "linkedlabel.h"
#include "panels/devicefilesview.h"
#include "panels/modelcard.h"
#include "panels/modelspanel.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/uikit.h"
#include "widgets/busydots.h"
#include "widgets/button.h"
#include "widgets/confirmation.h"
#include "widgets/edgescrollbar.h"
#include "widgets/librarydialog.h"

#include <algorithm>
#include <QDateTime>
#include <QDesktopServices>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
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
constexpr int kNameRole = Qt::UserRole + 1;    // section list: the section's name
constexpr int kCountRole = Qt::UserRole + 2;   // section list: how many items it has

struct SectionInfo { QString name, hint, action; QStringList columns; };
const QHash<QString, SectionInfo> &sectionInfo() {
    static const QHash<QString, SectionInfo> info{
        {"models", {"Models", "Models on this computer", "Import model…", {"Model", "Format", "Size", "Added", "Status"}}},
        {"adapters", {"Adapters", "Trained or imported LoRA weights", "Import adapter…", {"Adapter", "Base model", "Rank", "Size", "Status"}}},
        {"datasets", {"Datasets", "For training runs", "Import dataset…", {"Dataset", "Format", "Rows", "Size", "Status"}}},
        {"knowledge", {"Knowledge", "Documents chats can quote", "Add files…", {"Source", "Type", "Passages", "Added", "Status"}}},
        {"other", {"From other tools", "Models and data other apps keep on this computer", "Scan again", {"Item", "Found in", "Size", "Kind", "Status"}}}};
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

// Item list: the name over its second line in the first column, a toned dot before the status.
class ItemDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        return {QStyledItemDelegate::sizeHint(option, index).width(), option.fontMetrics.height() * 2 + 20};
    }
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);
        const QString value = opt.text;
        opt.text.clear();
        opt.widget->style()->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);
        const QRect area = opt.rect.adjusted(12, 0, -8, 0);
        const QFontMetrics &metrics = opt.fontMetrics;
        painter->save();
        painter->setFont(opt.font);
        if (index.column() == 0) {
            const int line = metrics.height();
            const int top = area.center().y() - line - 1;
            painter->setPen(QColor(Theme::textPrimary()));
            painter->drawText(QRect(area.left(), top, area.width(), line), Qt::AlignLeft | Qt::AlignVCenter,
                              metrics.elidedText(value, Qt::ElideRight, area.width()));
            painter->setPen(QColor(Theme::textSecondary()));
            painter->drawText(QRect(area.left(), top + line + 2, area.width(), line), Qt::AlignLeft | Qt::AlignVCenter,
                              metrics.elidedText(index.data(kLineRole).toString(), Qt::ElideMiddle, area.width()));
        } else if (index.column() == 4) {
            const QColor tone = toneColor(index.data(kToneRole).toString());
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(Qt::NoPen);
            painter->setBrush(tone);
            painter->drawEllipse(QPointF(area.left() + 3, area.center().y() + 0.5), 3, 3);
            painter->setPen(index.data(kToneRole).toString().isEmpty() ? QColor(Theme::textSecondary()) : tone);
            painter->drawText(area.adjusted(12, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter,
                              metrics.elidedText(value, Qt::ElideRight, area.width() - 12));
        } else {
            painter->setPen(QColor(Theme::textSecondary()));
            painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter, metrics.elidedText(value, Qt::ElideRight, area.width()));
        }
        painter->restore();
    }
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

    auto *root = new QHBoxLayout;
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(16);
    contentLayout()->addLayout(root, 1);

    // Left: the sections and the storage line.
    auto *side = new QWidget(this);
    side->setObjectName("librarySide");
    side->setFixedWidth(160);
    auto *sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(0, 4, 0, 0);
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
    sideLayout->addSpacing(12);
    sideLayout->addWidget(text("Storage", "hubSmallMeta", side));
    m_storage = text({}, "hubMeta", side);
    sideLayout->addWidget(m_storage);
    sideLayout->addStretch(1);
    root->addWidget(side);

    // Centre: the section's heading, search and main action, then its items.
    auto *centre = new QVBoxLayout;
    centre->setSpacing(10);
    auto *header = new QHBoxLayout;
    header->setSpacing(10);
    auto *heading = new QVBoxLayout;
    heading->setSpacing(2);
    m_title = text({}, "hubSectionTitle", this, false);
    m_hint = text({}, "hubMeta", this);
    heading->addWidget(m_title);
    heading->addWidget(m_hint);
    header->addLayout(heading, 1);
    m_search = new QLineEdit(this);
    m_search->setObjectName("librarySearch");
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Theme::coloredIcon("search", QColor(Theme::textMuted()), 16), QLineEdit::LeadingPosition);
    m_action = new Button(this);
    m_action->setObjectName("libraryAction");
    m_action->setProperty("primary", true);
    header->addWidget(m_action, 0, Qt::AlignVCenter);
    centre->addLayout(header);
    centre->addWidget(m_search);
    m_statusLine = text({}, "hubMeta", this);
    m_statusLine->setObjectName("libraryStatus");
    m_statusLine->hide();
    centre->addWidget(m_statusLine);
    m_busy = new BusyMessage(this);
    m_busy->setObjectName("libraryBusy");
    centre->addWidget(m_busy);
    m_list = new QTreeWidget(this);
    m_list->setObjectName("libraryList");
    m_list->setColumnCount(5);
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setItemDelegate(new ItemDelegate(m_list));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    UiKit::eyebrowHeader(m_list->header());
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int column = 1; column < 5; ++column) {
        m_list->header()->setSectionResizeMode(column, QHeaderView::Fixed);
        m_list->setColumnWidth(column, column == 1 ? 112 : column == 4 ? 100 : 76);
    }
    EdgeScrollBar::attach(m_list);
    centre->addWidget(m_list, 1);
    m_empty = text({}, "hubMeta", this);
    m_empty->setObjectName("libraryEmpty");
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->hide();
    centre->addWidget(m_empty, 1);
    root->addLayout(centre, 1);

    // Right: the selected item.
    auto *detailScroll = new QScrollArea(this);
    detailScroll->setObjectName("libraryDetailScroll");
    detailScroll->setWidgetResizable(true);
    detailScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    detailScroll->setFixedWidth(280);
    m_detail = new QWidget;
    m_detail->setObjectName("libraryDetail");
    auto *detail = new QVBoxLayout(m_detail);
    detail->setContentsMargins(16, 16, 16, 16);
    detail->setSpacing(10);
    m_detailName = text({}, "hubSectionTitle", m_detail);
    m_detailLine = text({}, "hubMeta", m_detail);
    detail->addWidget(m_detailName);
    detail->addWidget(m_detailLine);
    m_chips = new QHBoxLayout;
    m_chips->setSpacing(6);
    detail->addLayout(m_chips);
    auto *actions = new QHBoxLayout;
    actions->setSpacing(8);
    m_primary = new Button(m_detail);
    m_primary->setObjectName("libraryPrimary");
    m_primary->setProperty("primary", true);
    m_secondary = new Button(m_detail);
    m_secondary->setObjectName("librarySecondary");
    m_pin = new Button(m_detail);
    m_pin->setObjectName("libraryPin");
    m_pin->setFlat(true);
    m_pin->setProperty("quietFocus", true);
    m_pin->setFixedSize(34, 34);
    m_pin->setIconSize(QSize(16, 16));
    m_delete = new Button(m_detail);
    m_delete->setObjectName("libraryDelete");
    m_delete->setFlat(true);
    m_delete->setProperty("quietFocus", true);
    m_delete->setFixedSize(34, 34);
    m_delete->setIconSize(QSize(16, 16));
    m_delete->setProperty("themeIcon", "trash");
    m_delete->setIcon(Theme::coloredIcon("trash", QColor(Theme::textSecondary()), 16));
    actions->addWidget(m_primary);
    actions->addWidget(m_secondary);
    actions->addStretch(1);
    detail->addLayout(actions);
    auto *links = new QHBoxLayout;
    links->setSpacing(4);
    m_findBase = new Button("Find base model", m_detail);
    m_findBase->setObjectName("libraryFindBase");
    m_export = new Button("Export…", m_detail);
    m_export->setObjectName("libraryExport");
    m_discoverLink = new Button("View in Discover", m_detail);
    m_discoverLink->setObjectName("libraryDiscoverLink");
    for (auto *link : {m_findBase, m_export, m_discoverLink}) {
        link->setFlat(true);
        link->hide();   // each section shows the ones that apply
        links->addWidget(link);
    }
    links->addStretch(1);
    links->addWidget(m_pin);
    links->addWidget(m_delete);
    detail->addLayout(links);
    m_facts = new QGridLayout;
    m_facts->setHorizontalSpacing(12);
    m_facts->setVerticalSpacing(8);
    m_facts->setColumnStretch(1, 1);
    detail->addSpacing(4);
    detail->addLayout(m_facts);
    m_note = text({}, "hubMeta", m_detail);
    m_note->setObjectName("libraryNote");
    detail->addWidget(m_note);
    detail->addStretch(1);
    detailScroll->setWidget(m_detail);
    detailScroll->hide();   // until an item is selected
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
    connect(m_delete, &QPushButton::clicked, this, [this] { act("delete"); });
    connect(m_export, &QPushButton::clicked, this, [this] { act("Export…"); });
    connect(m_findBase, &QPushButton::clicked, this, [this] {
        if (const Row *row = selectedRow()) emit openModelRequested(row->data.value("base_model").toString());
    });
    connect(m_discoverLink, &QPushButton::clicked, this, [this] {
        if (const Row *row = selectedRow()) emit openModelRequested(row->data.value("ref").toString());
    });
    connect(m_pin, &QPushButton::clicked, this, [this] {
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
        if (!guard || status != 200) return;
        const auto values = doc.object();
        const double models = values.value("models").toObject().value("bytes").toDouble(-1);
        const double free = values.value("free_bytes").toDouble(-1);
        QStringList lines, usage;
        if (models >= 0) usage << ModelCard::formatBytes(qint64(models)) + " in models";
        if (free >= 0) usage << ModelCard::formatBytes(qint64(free)) + " free";
        lines << usage;
        const QString folder = values.value("data_directory").toString();
        if (!folder.isEmpty()) lines << Linked::shortPath(folder);
        guard->m_storage->setText(lines.join("\n"));
        guard->m_storage->setToolTip(folder);
    });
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
    m_hint->setText(info.hint);
    m_action->setText(info.action);
    const QString iconName = section == "other" ? "refresh-cw" : section == "knowledge" ? "plus" : "file-up";
    m_action->setProperty("themeIcon", iconName);
    m_action->setIcon(Theme::coloredIcon(iconName, QColor(Theme::accentText()), 16));
    m_search->setPlaceholderText("Search " + info.name.toLower() + "…");
    m_search->setAccessibleName("Search " + info.name);
    m_list->setHeaderLabels(info.columns);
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

void LibraryPanel::setSectionData(const QString &section, const QJsonArray &items) {
    m_data[section] = items;
    renderSections();
    if (section == m_section) renderList();
}

void LibraryPanel::setLoadedModel(const QString &id) {
    if (id == m_loadedModel) return;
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
    row.name = model.value("name").toString(row.id);
    row.line = ref != row.name ? ref : source == "huggingface" ? QString("Hugging Face") : Linked::shortPath(path);
    row.path = path;
    const bool gguf = path.endsWith(".gguf", Qt::CaseInsensitive) || source == "ollama";
    row.c2 = gguf ? "GGUF" : "Safetensors";
    row.c3 = ModelCard::formatSizeMb(model.value("size_mb").toDouble());
    row.c4 = dateOrDash(model.value("downloaded_at").toString());
    const bool missing = model.value("missing").toBool();
    const bool linked = Linked::isLinked(model);
    const bool loaded = !m_loadedModel.isEmpty() && (row.id == m_loadedModel || ref == m_loadedModel);
    row.status = missing ? "Missing" : loaded ? "Loaded" : linked ? "Linked" : "Ready";
    row.tone = missing ? "error" : loaded ? "ok" : "";
    for (const auto &chip : {model.value("architecture").toString(), model.value("license").toString()})
        if (!chip.isEmpty()) row.chips << chip;
    row.chips << (source == "huggingface" ? "Hugging Face" : source == "ollama" ? "Ollama" : "Imported");
    row.primary = loaded ? "Unload" : "Load";
    row.secondary = fileExists(path) ? "Show in folder" : QString();
    row.facts << qMakePair(QString("Location"), path.isEmpty() ? QString("—") : Linked::shortPath(path));
    QStringList fits;
    for (const auto &value : m_data.value("adapters")) {
        const auto adapter = value.toObject();
        const QString base = adapter.value("base_model").toString();
        if (!base.isEmpty() && (base == row.id || base == ref)) fits << adapter.value("name").toString(adapter.value("id").toString());
    }
    row.facts << qMakePair(QString("Adapters"), fits.isEmpty() ? QString("None yet") : fits.join(", "));
    const bool trainable = model.value("trainable").toBool(true);
    row.facts << qMakePair(QString("Training"), trainable ? QString("Can train adapters")
                                                          : model.value("trainable_reason").toString("Not trainable"));
    row.note = missing ? "Its files are gone. Put them back, or delete it here."
             : loaded ? "Loaded for chat."
             : linked ? "Linked in place; deleting it here only removes the link." : QString();
    row.removable = true;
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
    row.line = adapter.value("training_job_id").toString().isEmpty()
        ? (Linked::isLinked(adapter) ? "Linked from " + Linked::shortPath(Linked::folderOf(adapter)) : QString("Imported"))
        : "From a training run" + (trained.isEmpty() ? QString() : " · " + displayDate(trained));
    row.path = adapter.value("path").toString();
    row.c2 = base.isEmpty() ? QString("—") : lastSegment(base);
    const int rank = adapter.value("rank").toInt();
    row.c3 = rank > 0 ? QString::number(rank) : QString("—");
    row.c4 = ModelCard::formatSizeMb(adapter.value("size_mb").toDouble());
    const bool missing = adapter.value("missing").toBool();
    const bool active = !m_activeAdapter.isEmpty() && row.id == m_activeAdapter;
    row.status = missing ? "Missing" : active ? "Active" : "Ready";
    row.tone = missing ? "error" : active ? "ok" : "";
    const QString method = adapter.value("method").toString().toLower();
    row.chips << (method == "qlora" ? "QLoRA" : "LoRA");
    if (rank > 0) row.chips << QString("r%1").arg(rank);
    if (adapter.value("size_mb").toDouble() > 0) row.chips << row.c4;
    row.primary = active ? "Deactivate" : "Activate";
    row.secondary = adapter.value("training_job_id").toString().isEmpty() ? QString() : "View run";
    row.facts << qMakePair(QString("Base model"), base.isEmpty() ? QString("—") : base);
    row.facts << qMakePair(QString("Created"), dateOrDash(trained));
    row.facts << qMakePair(QString("Location"), row.path.isEmpty() ? QString("—") : Linked::shortPath(row.path));
    row.note = active ? "Active for chats that use its base model."
             : missing ? "Its files are gone. Put them back, or remove it here." : QString();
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
    row.line = Linked::isLinked(dataset) ? "Linked from " + Linked::shortPath(Linked::folderOf(dataset))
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
    if (!row) return;
    m_detailName->setText(breakable(row->name));
    m_detailLine->setText(breakable(row->line));
    m_detailLine->setVisible(!row->line.isEmpty());
    while (auto *item = m_chips->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    for (const auto &chip : row->chips) m_chips->addWidget(text(chip, "libraryChip", m_detail, false));
    m_chips->addStretch(1);
    m_primary->setText(row->primary);
    m_primary->setVisible(!row->primary.isEmpty());
    const bool missing = row->data.value("missing").toBool();
    m_primary->setEnabled(!(missing && QStringList{"Load", "Activate", "New run with this"}.contains(row->primary)) &&
                          !(row->primary == "Re-index" && (row->path.isEmpty() || m_indexing)));
    m_primary->setProperty("primary", row->primary != "Delete…");
    m_primary->setProperty("destructive", row->primary == "Delete…");
    m_primary->style()->unpolish(m_primary);
    m_primary->style()->polish(m_primary);
    m_secondary->setText(row->secondary);
    m_secondary->setVisible(!row->secondary.isEmpty());
    m_delete->setVisible(row->removable);
    m_delete->setToolTip(m_section == "knowledge" || Linked::isLinked(row->data) ? "Remove" : "Delete");
    m_delete->setAccessibleName(m_delete->toolTip() + " " + row->name);
    const bool canPin = !row->key.isEmpty();
    m_pin->setVisible(canPin);
    if (canPin) {
        const bool on = pinned(row->key);
        m_pin->setProperty("pinned", on);
        m_pin->setProperty("themeIcon", "pin");
        m_pin->setProperty("themeIconTone", on ? QVariant("accent") : QVariant());
        m_pin->setIcon(Theme::coloredIcon("pin", QColor(on ? Theme::accentPrimary() : Theme::textSecondary()), 16));
        m_pin->setToolTip(on ? "Unpin" : "Pin");
        m_pin->setAccessibleName((on ? "Unpin " : "Pin ") + row->name);
    }
    const auto meta = row->data.value("meta").toObject();
    m_findBase->setVisible(m_section == "adapters" && meta.value("linked").toBool() && meta.contains("base_available") &&
                           !meta.value("base_available").toBool() && !row->data.value("base_model").toString().isEmpty());
    m_export->setVisible(m_section == "adapters" && !missing);
    const QString ref = row->data.value("ref").toString();
    m_discoverLink->setVisible(m_section == "models" && row->data.value("source").toString() == "huggingface" && ref.count('/') == 1);
    while (auto *item = m_facts->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    int line = 0;
    for (const auto &fact : row->facts) {
        auto *key = text(fact.first, "hubSmallMeta", m_detail, false);
        auto *value = text(breakable(fact.second), "hubMeta", m_detail);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_facts->addWidget(key, line, 0, Qt::AlignTop);
        m_facts->addWidget(value, line++, 1);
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
        else if (action == "Unload") emit unloadRequested();
        else if (action == "delete") m_models->deleteModel(row.id);
    } else if (m_section == "adapters") {
        if (action == "Activate" || action == "Deactivate") activateAdapter(row.id, action == "Activate");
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

void LibraryPanel::setStatus(const QString &status, const QString &tone) {
    m_statusLine->setText(status);
    m_statusLine->setProperty("state", tone);
    m_statusLine->style()->unpolish(m_statusLine);
    m_statusLine->style()->polish(m_statusLine);
    m_statusLine->setVisible(!status.isEmpty());
}

void LibraryPanel::activateAdapter(const QString &id, bool activate) {
    if (!m_client || !m_client->isReady()) return;
    setStatus(activate ? "Activating adapter (loading the base model and its weights)…" : "Clearing the active adapter…");
    m_primary->setEnabled(false);
    const QPointer<LibraryPanel> guard(this);
    m_client->post("/inference/adapter", QJsonObject{{"adapter_id", activate ? id : QString()}},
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
    } else if (!Ui::confirmRemoval(this, "Delete adapter?", "Delete “" + id + "” and its local weights? Export a copy first if you want to keep it.")) {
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

void LibraryPanel::changeEvent(QEvent *event) {
    BasePanel::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) fitSections();
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
        m_sections->viewport()->update();
        m_list->viewport()->update();
    }
}
