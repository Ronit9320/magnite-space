#include "panels/datasethubview.h"
#include "linkedlabel.h"

#include "backend_client.h"
#include "dataset_downloads.h"
#include "panels/datasetimportdialog.h"
#include "panels/hubui.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/button.h"
#include "widgets/clicksurface.h"
#include "widgets/confirmation.h"
#include "widgets/docscontentview.h"
#include "widgets/emptystate.h"
#include "widgets/flowlayout.h"
#include "widgets/progressbar.h"
#include "widgets/tabwidget.h"

#include <QButtonGroup>
#include <QDateTime>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QResizeEvent>
#include <QStyle>
#include <QTabBar>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextList>
#include <QTableWidget>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

using namespace HubUi;

namespace {
constexpr int NarrowPage = 900;   // below this the page's side panel moves under the tabs

void clear(QLayout *layout) {
    while (auto *item = layout->takeAt(0)) {
        if (auto *child = item->layout()) clear(child);
        if (auto *widget = item->widget()) { widget->hide(); widget->deleteLater(); }
        delete item;
    }
}

QString sizeText(double bytes) {
    return bytes > 0 ? QLocale().formattedDataSize(qint64(bytes), 1, QLocale::DataSizeTraditionalFormat)
                     : QStringLiteral("Not reported");
}

QString dateText(const QString &iso) {
    const auto when = QDateTime::fromString(iso, Qt::ISODate);
    return when.isValid() ? QLocale().toString(when.date(), "MMM yyyy") : QStringLiteral("Not reported");
}

QString tagLabel(QString tag) {
    tag.replace('-', ' ');
    if (!tag.isEmpty()) tag[0] = tag[0].toUpper();
    return tag;
}

QStringList labels(const QJsonValue &values) {
    QStringList result;
    for (const auto &value : values.toArray()) result << tagLabel(value.toString());
    return result;
}

QString listText(const QStringList &values, int most = 4) {
    if (values.isEmpty()) return QStringLiteral("Not reported");
    if (values.size() > most) return values.mid(0, most).join(", ") + QString(" +%1").arg(values.size() - most);
    return values.join(", ");
}

// "10K<n<100K" reads as "10K–100K"; "n<1K" as "Under 1K"; "n>1T" as "Over 1T".
QString rowRange(const QString &category) {
    if (category.isEmpty()) return QStringLiteral("Not reported");
    if (category.startsWith("n<")) return "Under " + category.mid(2);
    if (category.startsWith("n>")) return "Over " + category.mid(2);
    const auto parts = category.split("<n<");
    return parts.size() == 2 ? parts[0] + "–" + parts[1] : category;
}

// A card shows a few lines of the summary; the page shows all of it.
QString clip(const QString &text, int most) {
    if (text.size() <= most) return text;
    const int cut = text.lastIndexOf(' ', most);
    return text.left(cut > most / 2 ? cut : most).trimmed() + QStringLiteral("…");
}

QString title(const QJsonObject &dataset) {
    const auto pretty = dataset.value("pretty_name").toString().trimmed();
    return pretty.isEmpty() ? dataset.value("repo").toString().section('/', 1) : pretty;
}

QString languagesText(const QJsonArray &languages) {
    if (languages.isEmpty()) return QStringLiteral("Not reported");
    if (languages.size() > 3) return QString("%1 languages").arg(languages.size());
    QStringList codes;
    for (const auto &value : languages) codes << value.toString();
    return codes.join(", ");
}

// Whether the first rows train as they are, or which columns the download will suggest.
struct Fit { QString headline, state, body; };
Fit trainingFit(const QJsonObject &detail) {
    if (detail.value("columns").toArray().isEmpty()) {
        const auto error = detail.value("viewer_error").toString();
        return {"Rows not available", "warn",
                error.isEmpty() ? QStringLiteral("Hugging Face did not return this dataset’s first rows.") : error};
    }
    if (!detail.value("needs_mapping").toBool())
        return {"Ready to train", "ok", "Magnite recognises these columns and turns each row into a training sample."};
    const auto suggested = detail.value("suggested").toObject();
    const auto kind = suggested.value("kind").toString();
    QString guess = "the columns to use";
    if (kind == "prompt_response") guess = QString("“%1” as the prompt and “%2” as the reply").arg(suggested.value("prompt").toString(), suggested.value("response").toString());
    else if (kind == "messages") guess = QString("the chat in “%1”").arg(suggested.value("messages").toString());
    else if (kind == "text") guess = QString("the text in “%1”").arg(suggested.value("text").toString());
    return {"Choose columns when downloading", "warn",
            "These columns are not a format Magnite knows. The download suggests " + guess + "; you can change it there."};
}

Button *datasetLink(const QString &text, const QString &repo, QWidget *parent) {
    auto *button = new Button(text, parent);
    button->setObjectName("hubModelName");
    button->setProperty("wordWrap", true);
    button->setProperty("leftAligned", true);
    button->setProperty("flushLabel", true);
    button->setProperty("noFill", true);   // the card shows the hover, not a box around the name
    button->setFlat(true);
    button->setMinimumWidth(0);
    auto policy = QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    button->setSizePolicy(policy);
    button->setAccessibleName("Open dataset " + repo);
    button->setToolTip(repo);
    button->setAutoDefault(false);
    return button;
}

QLabel *icon(const QString &name, QWidget *parent, int size = 13) {
    auto *mark = label({}, "hubSmallMeta", parent);
    mark->setProperty("themeIcon", name);
    mark->setPixmap(Theme::coloredIcon(name, QColor(Theme::textMuted()), size).pixmap(size, size));
    mark->setFixedSize(size + 1, size + 1);
    mark->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return mark;
}

// A tab's page that only claims height while it is the one shown. QTabWidget otherwise sizes
// every tab to its tallest page, so a short tab would scroll on past its end.
class TabPage : public QWidget {
public:
    using QWidget::QWidget;
    QSize sizeHint() const override { return isHidden() ? QSize(0, 0) : QWidget::sizeHint(); }
    QSize minimumSizeHint() const override { return isHidden() ? QSize(0, 0) : QWidget::minimumSizeHint(); }
    int heightForWidth(int width) const override { return isHidden() ? 0 : QWidget::heightForWidth(width); }
};

void setTone(QLabel *label, const QString &state) {
    label->setProperty("state", state);
    label->style()->unpolish(label);
    label->style()->polish(label);
}
}

DatasetHubView::DatasetHubView(QWidget *parent) : QWidget(parent) {
    setObjectName("datasetHubView");
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    // Two pages in one column, one shown at a time: a hidden page takes no height (unlike a stack).
    m_list = new QWidget(this);
    m_details = new QWidget(this);
    m_details->hide();
    outer->addWidget(m_list);
    outer->addWidget(m_details);
    m_detailLayout = new QVBoxLayout(m_details);
    m_detailLayout->setContentsMargins(0, 0, 0, 16);
    m_detailLayout->setSpacing(18);

    auto *layout = new QVBoxLayout(m_list);
    layout->setContentsMargins(0, 0, 0, 16);
    layout->setSpacing(18);
    auto *head = new QHBoxLayout;
    head->setSpacing(16);
    head->addWidget(label("Datasets", "hubPageTitle", m_list), 1);
    auto *views = new QHBoxLayout;
    views->setSpacing(2);
    m_views = new QButtonGroup(this);
    for (const auto &name : {QString("Discover"), QString("Your datasets")}) {
        auto *tab = new QPushButton(name, m_list);
        tab->setObjectName("datasetSourceTab");
        tab->setCheckable(true);
        tab->setAccessibleName(name);
        tab->setCursor(Qt::PointingHandCursor);
        m_views->addButton(tab, m_views->buttons().size());
        views->addWidget(tab);
    }
    m_views->button(0)->setChecked(true);
    connect(m_views, &QButtonGroup::idClicked, this, [this](int id) { showLocal(id == 1); });
    head->addLayout(views);
    layout->addLayout(head);

    // Downloads run above both lists, like the model download strip.
    m_downloadsBox = new QWidget(m_list);
    m_downloadsList = new QVBoxLayout(m_downloadsBox);
    m_downloadsList->setContentsMargins(0, 0, 0, 0);
    m_downloadsList->setSpacing(8);
    m_downloadsBox->hide();
    layout->addWidget(m_downloadsBox);

    // ---- Discover
    m_discover = new QWidget(m_list);
    auto *discover = new QVBoxLayout(m_discover);
    discover->setContentsMargins(0, 0, 0, 0);
    discover->setSpacing(14);
    auto *searchRow = new QHBoxLayout;
    m_search = new QLineEdit(m_discover);
    m_search->setObjectName("hubSearch");
    m_search->setAccessibleName("Search Hugging Face datasets");
    m_search->setPlaceholderText("Search datasets, publishers or topics, e.g. alpaca, ultrachat");
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Theme::coloredIcon("search", QColor(Theme::textMuted()), 16), QLineEdit::LeadingPosition);
    auto *searchButton = new Button("Search", m_discover);
    searchButton->setObjectName("primaryBtn");
    auto *importFile = new Button("Import a file…", m_discover);
    importFile->setObjectName("datasetHubImportFile");
    searchRow->addWidget(m_search, 1);
    searchRow->addWidget(searchButton);
    searchRow->addWidget(importFile);
    discover->addLayout(searchRow);
    connect(searchButton, &QPushButton::clicked, this, &DatasetHubView::search);
    connect(m_search, &QLineEdit::returnPressed, this, &DatasetHubView::search);
    connect(importFile, &QPushButton::clicked, this, [this] {
        auto *dialog = new DatasetImportDialog(m_client, m_downloads, window());
        connect(dialog, &DatasetImportDialog::imported, this, [this] { refreshLocal(); emit datasetsChanged(); });
        dialog->openFile({});
    });
    m_resultCount = label({}, "hubMeta", m_discover);
    m_resultCount->setObjectName("datasetResultCount");
    discover->addWidget(m_resultCount);
    m_status = label({}, "statusLabel", m_discover);
    m_status->hide();
    discover->addWidget(m_status);
    m_cardHost = new QWidget(m_discover);
    m_flow = new FlowLayout(m_cardHost, 14, 14);
    m_flow->setColumnMinimumWidth(380);
    m_flow->setContentsMargins(0, 0, 0, 0);
    discover->addWidget(m_cardHost);
    layout->addWidget(m_discover);

    // ---- Your datasets
    m_local = new QWidget(m_list);
    auto *local = new QVBoxLayout(m_local);
    local->setContentsMargins(0, 0, 0, 0);
    local->setSpacing(12);
    auto *localHead = new QHBoxLayout;
    m_localCount = label({}, "hubMeta", m_local);
    localHead->addWidget(m_localCount, 1);
    auto *localImport = new Button("Import a file…", m_local);
    connect(localImport, &QPushButton::clicked, importFile, &QPushButton::click);
    localHead->addWidget(localImport);
    local->addLayout(localHead);
    m_localEmpty = new EmptyState("database", "No datasets yet",
                                  "Download one from Discover, import a file, or paste text from Training.", m_local);
    local->addWidget(m_localEmpty);
    m_localList = new QVBoxLayout;
    m_localList->setSpacing(8);
    local->addLayout(m_localList);
    m_local->hide();
    layout->addWidget(m_local);
    layout->addStretch(1);
}

void DatasetHubView::setBackendClient(BackendClient *client) {
    m_client = client;
    if (m_loaded) { search(); refreshLocal(); }
}

void DatasetHubView::setDatasetDownloads(DatasetDownloads *downloads) {
    if (m_downloads) disconnect(m_downloads, nullptr, this, nullptr);
    m_downloads = downloads;
    if (!downloads) return;
    connect(downloads, &DatasetDownloads::changed, this, &DatasetHubView::renderDownloads);
    connect(downloads, &DatasetDownloads::finished, this, [this] { refreshLocal(); emit datasetsChanged(); });
    renderDownloads();
}

void DatasetHubView::activate() {
    if (m_loaded || !m_client || !m_client->isReady()) return;
    m_loaded = true;
    search();
    refreshLocal();
}

void DatasetHubView::showLocal(bool local) {
    if (auto *tab = m_views->button(local ? 1 : 0)) tab->setChecked(true);
    m_discover->setVisible(!local);
    m_local->setVisible(local);
    if (showingDetails()) backToList();
}

void DatasetHubView::openDownload(const QString &repo) {
    auto *dialog = new DatasetImportDialog(m_client, m_downloads, window());
    connect(dialog, &DatasetImportDialog::imported, this, [this] { refreshLocal(); emit datasetsChanged(); });
    dialog->openHub(repo);
}

bool DatasetHubView::downloaded(const QString &repo) const { return m_localRepos.contains(repo.toLower()); }

bool DatasetHubView::showingDetails() const { return !m_details->isHidden(); }

void DatasetHubView::status(const QString &message, const QString &state) {
    m_status->setText(message);
    setTone(m_status, state);
    m_status->setVisible(!message.isEmpty());
}

void DatasetHubView::search() {
    if (!m_client || !m_client->isReady()) { status("Connect to the backend to search datasets.", "warn"); return; }
    m_query = m_search->text().trimmed();
    const int generation = ++m_searchGeneration;
    m_searching = true;
    m_resultCount->setText("Searching Hugging Face…");
    status({});
    QUrlQuery params;
    params.addQueryItem("q", m_query);
    params.addQueryItem("limit", "24");
    QPointer<DatasetHubView> self(this);
    m_client->get("/datasets/hub/search?" + params.toString(QUrl::FullyEncoded), [self, generation](int code, const QJsonDocument &doc) {
        if (!self || generation != self->m_searchGeneration) return;
        self->m_searching = false;
        if (code != 200 || !doc.isArray()) {
            self->m_resultCount->clear();
            self->status(DatasetDownloads::errorText(code, doc), "error");
            return;
        }
        self->m_results = doc.array();
        self->renderResults();
    });
}

void DatasetHubView::renderResults() {
    clear(m_flow);
    const int count = m_results.size();
    if (!m_searching)
        m_resultCount->setText(count == 0 ? (m_query.isEmpty() ? QStringLiteral("No datasets found.") : "No datasets match “" + m_query + "”. Try other words, or an exact org/name.")
                               : countOf(count, "dataset") + (m_query.isEmpty() ? QStringLiteral(" · Popular for text generation") : " · “" + m_query + "”"));
    for (const auto &value : m_results) {
        const auto item = value.toObject();
        const auto repo = item.value("repo").toString();
        auto *card = new QFrame(m_cardHost);
        card->setObjectName("datasetHubCard");
        card->setProperty("repo", repo);
        card->setMinimumWidth(300);
        ClickSurface::install(card, [this, repo] { openDetails(repo); });
        auto *body = new QVBoxLayout(card);
        body->setContentsMargins(18, 16, 18, 14);
        body->setSpacing(10);

        auto *top = new QHBoxLayout;
        top->setSpacing(6);
        top->addWidget(publisherRow(item.value("author").toString(repo.section('/', 0, 0)), card), 1);
        if (downloaded(repo)) top->addWidget(pill("✓ Downloaded", card, "hubLocalPill"));
        if (item.value("gated").toBool()) {
            auto *gated = pill("Needs access", card);
            gated->setToolTip("The publisher asks you to request access on Hugging Face first");
            top->addWidget(gated);
        }
        auto *download = new Button("Download", card);
        download->setObjectName("hubCardCompare");   // the card's small action, as Compare on model cards
        download->setProperty("datasetAction", "download");
        download->setAccessibleName("Download " + repo);
        download->setFixedHeight(28);
        download->setAutoDefault(false);
        connect(download, &QPushButton::clicked, this, [this, repo] { openDownload(repo); });
        top->addWidget(download);
        body->addLayout(top);

        auto *name = datasetLink(title(item), repo, card);
        connect(name, &QPushButton::clicked, this, [this, repo] { openDetails(repo); });
        body->addWidget(name);
        const auto summary = item.value("summary").toString();
        auto *description = label(summary.isEmpty() ? QStringLiteral("No description on the dataset card.") : clip(summary, 150),
                                  "hubCardDescription", card);
        description->setMinimumHeight(34);
        if (summary.size() > 150) description->setToolTip(summary);
        body->addWidget(description);
        QStringList tags = labels(item.value("tasks")).mid(0, 2);
        if (!item.value("license").toString().isEmpty()) tags << item.value("license").toString();
        addPills(body, tags);

        auto *metrics = new QHBoxLayout;
        for (const auto &metric : QList<QPair<QString, QString>>{
                 {"Rows", rowRange(item.value("size_category").toString())},
                 {"Languages", languagesText(item.value("languages").toArray())},
                 {"Updated", dateText(item.value("last_modified").toString())}}) {
            auto *column = new QVBoxLayout;
            column->setSpacing(6);
            column->addWidget(label(metric.first, "hubSmallMeta", card));
            const bool unknown = metric.second == "Not reported";
            auto *value = label(unknown ? QStringLiteral("—") : metric.second, "hubCardValue", card);
            value->setProperty("unknown", unknown);
            column->addWidget(value);
            metrics->addLayout(column, 1);
        }
        body->addLayout(metrics);
        body->addStretch();
        auto *line = new QFrame(card);
        line->setObjectName("hubRule");
        line->setFixedHeight(1);
        body->addWidget(line);
        auto *footer = new QHBoxLayout;
        footer->setSpacing(6);
        footer->addWidget(icon("download", card));
        footer->addWidget(label(countLabel(item.value("downloads").toDouble()) + "  ·  " + countLabel(item.value("likes").toDouble()) + " likes",
                                "hubSmallMeta", card), 1);
        auto *details = new Button("View dataset →", card);
        details->setObjectName("hubViewDetails");
        details->setFlat(true);
        details->setMinimumWidth(100);
        details->setAccessibleName("View details for " + repo);
        connect(details, &QPushButton::clicked, this, [this, repo] { openDetails(repo); });
        footer->addWidget(details);
        body->addLayout(footer);
        m_flow->addWidget(card);
    }
}

void DatasetHubView::openDetails(const QString &repo) {
    if (repo.isEmpty()) return;
    m_detailRepo = repo;
    m_detailError.clear();
    m_detail = m_detailCache.value(repo);
    m_detailLoading = m_detail.isEmpty();   // a page opened before shows at once, and refreshes quietly
    m_list->hide();
    m_details->show();
    renderDetails();
    emit pageChanged();
    if (!m_client || !m_client->isReady()) return;
    const int generation = ++m_detailGeneration;
    QUrlQuery params;
    params.addQueryItem("repo", repo);
    QPointer<DatasetHubView> self(this);
    m_client->get("/datasets/hub/detail?" + params.toString(QUrl::FullyEncoded), [self, generation, repo](int code, const QJsonDocument &doc) {
        if (!self || generation != self->m_detailGeneration || repo != self->m_detailRepo) return;
        const bool wasLoading = self->m_detailLoading;
        self->m_detailLoading = false;
        if (code == 200 && doc.isObject()) {
            const bool changed = doc.object() != self->m_detail;
            self->m_detail = doc.object();
            self->m_detailCache.insert(repo, self->m_detail);
            if (changed || wasLoading) self->renderDetails();
        } else if (wasLoading) {
            self->m_detailError = DatasetDownloads::errorText(code, doc);
            self->renderDetails();
        }
    });
}

void DatasetHubView::backToList() {
    ++m_detailGeneration;
    m_detailRepo.clear();
    m_details->hide();
    m_list->show();
    clear(m_detailLayout);
    m_tabs = nullptr;
    m_rail = nullptr;
    m_detailColumns = nullptr;
    emit pageChanged();
}

void DatasetHubView::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    updateColumns();
}

void DatasetHubView::updateColumns() {
    if (!m_detailColumns || !m_rail) return;
    const bool narrow = width() < NarrowPage;
    m_detailColumns->setDirection(narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    m_rail->setMaximumWidth(narrow ? QWIDGETSIZE_MAX : 380);
    m_rail->setSizePolicy(narrow ? QSizePolicy::Preferred : QSizePolicy::Fixed, QSizePolicy::Preferred);
}

void DatasetHubView::renderDetails() {
    const int previousTab = m_tabs ? m_tabs->currentIndex() : 0;
    clear(m_detailLayout);
    m_tabs = nullptr;
    m_rail = nullptr;
    m_detailColumns = nullptr;
    const auto &data = m_detail;
    const auto repo = m_detailRepo;
    auto *back = new Button("← Back to datasets", m_details);
    back->setFlat(true);
    back->setObjectName("hubBack");
    connect(back, &QPushButton::clicked, this, &DatasetHubView::backToList);
    m_detailLayout->addWidget(back, 0, Qt::AlignLeft);

    // Until the page's data arrives there is nothing worth showing but that it is coming.
    if (m_detailLoading || !m_detailError.isEmpty()) {
        m_detailLayout->addSpacing(80);
        auto *note = label(m_detailLoading ? QStringLiteral("Loading…") : m_detailError, "hubMeta", m_details);
        note->setObjectName("datasetDetailNote");
        note->setAlignment(Qt::AlignHCenter);
        m_detailLayout->addWidget(note);
        if (!m_detailError.isEmpty()) {
            auto *retry = new Button("Try again", m_details);
            connect(retry, &QPushButton::clicked, this, [this, repo] { openDetails(repo); });
            m_detailLayout->addWidget(retry, 0, Qt::AlignHCenter);
        }
        m_detailLayout->addStretch();
        return;
    }

    // ---- Heading: who publishes it, its name and summary; download on the right.
    auto *heading = new QHBoxLayout;
    heading->setSpacing(22);
    auto *identityBody = new QWidget(m_details);
    auto *identity = new QVBoxLayout(identityBody);
    identity->setContentsMargins(0, 0, 0, 0);
    identity->setSpacing(10);
    identity->addWidget(publisherRow(data.value("author").toString(repo.section('/', 0, 0)), identityBody));
    auto *name = label(title(data), "hubDetailTitle", identityBody);
    name->setAccessibleName("Dataset " + repo);
    identity->addWidget(name);
    if (title(data) != repo.section('/', 1)) identity->addWidget(label(repo, "hubSmallMeta", identityBody));
    const auto summary = data.value("summary").toString();
    if (!summary.isEmpty()) identity->addWidget(label(summary, "hubMeta", identityBody));
    QStringList tags = labels(data.value("tasks")).mid(0, 3);
    tags << labels(data.value("modalities")).mid(0, 2);
    if (data.value("gated").toBool()) tags << "Needs access";
    addPills(identity, tags);
    heading->addWidget(identityBody, 1);
    auto *actions = new QVBoxLayout;
    actions->setSpacing(8);
    auto *download = new Button("Download for training", m_details);
    download->setObjectName("datasetDetailDownload");
    download->setProperty("primary", true);
    connect(download, &QPushButton::clicked, this, [this, repo] { openDownload(repo); });
    actions->addWidget(download);
    auto *page = new Button("Open on Hugging Face", m_details);
    page->setObjectName("datasetDetailPage");
    connect(page, &QPushButton::clicked, this, [repo] { QDesktopServices::openUrl(QUrl("https://huggingface.co/datasets/" + repo)); });
    actions->addWidget(page);
    if (downloaded(repo)) actions->addWidget(pill("✓ In your datasets", m_details, "hubLocalPill"), 0, Qt::AlignHCenter);
    actions->addStretch();
    heading->addLayout(actions);
    m_detailLayout->addLayout(heading);

    // ---- Four numbers, as on a model's page.
    const auto splits = data.value("splits").toArray();
    double rows = 0, bytes = 0;
    QSet<QString> configs;
    for (const auto &value : splits) {
        rows += value.toObject().value("rows").toDouble();
        bytes += value.toObject().value("bytes").toDouble();
        configs.insert(value.toObject().value("config").toString());
    }
    auto *stats = new QFrame(m_details);
    stats->setObjectName("hubStats");
    auto *statRow = new QHBoxLayout(stats);
    statRow->setContentsMargins(0, 0, 0, 0);
    statRow->setSpacing(0);
    const QString spread = splits.isEmpty() ? QStringLiteral("Splits not reported")
        : configs.size() > 1 ? QString("Across %1 subsets").arg(configs.size()) : "Across " + countOf(splits.size(), "split");
    for (const auto &entry : QList<std::array<QString, 3>>{
             {"Rows", rows > 0 ? number(rows) : QStringLiteral("—"), spread},
             {"Download size", bytes > 0 ? sizeText(bytes) : QStringLiteral("—"), "Every split, as Parquet"},
             {"License", known(data.value("license").toString()), "Review the publisher’s terms"},
             {"Downloads", countLabel(data.value("downloads").toDouble()), "Publisher’s monthly count"}}) {
        auto *cell = new QFrame(stats);
        cell->setObjectName("hubStatCell");
        cell->setProperty("first", statRow->count() == 0);
        auto *column = new QVBoxLayout(cell);
        column->setContentsMargins(20, 17, 20, 17);
        column->setSpacing(7);
        column->addWidget(label(entry[0], "hubSmallMeta", cell));
        column->addWidget(label(entry[1], "hubStatValue", cell));
        column->addWidget(label(entry[2], "hubSmallMeta", cell));
        statRow->addWidget(cell, 1);
    }
    m_detailLayout->addWidget(stats);

    // ---- Tabs on the left, the training fit and facts on the right.
    m_detailColumns = new QBoxLayout(QBoxLayout::LeftToRight);
    m_detailColumns->setSpacing(24);
    m_tabs = new TabWidget(m_details);
    m_tabs->setObjectName("hubDetailTabs");
    m_tabs->setDocumentMode(true);
    m_tabs->tabBar()->setProperty("underline", true);
    m_tabs->tabBar()->setElideMode(Qt::ElideNone);
    auto tab = [this](const QString &name) {
        auto *page = new TabPage(m_tabs);
        auto *layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 18, 0, 0);
        layout->setSpacing(18);
        m_tabs->addTab(page, name);
        return layout;
    };
    const auto viewerError = data.value("viewer_error").toString();
    const auto previewSplit = data.value("preview_split").toObject();
    const QString splitName = previewSplit.isEmpty() ? QString()
        : (previewSplit.value("config").toString() == "default" ? QString() : previewSplit.value("config").toString() + " / ") + previewSplit.value("split").toString();

    auto *overview = tab("Dataset card");
    auto *card = surface(overview->parentWidget());
    // The page already shows the title: a card that opens with its own "# Title" starts below it.
    QString readme = data.value("readme").toString().trimmed();
    if (readme.startsWith("# ")) readme = readme.section('\n', 1).trimmed();
    // A text view lays the card out once per width and paints only what is on screen; a QLabel
    // re-lays out all of it on every size query and paints all of it on every scroll step.
    auto *readmeText = new DocsTextView(card->parentWidget());
    readmeText->setObjectName("datasetReadme");
    readmeText->setReferenceMarkdown(readme.isEmpty() ? QStringLiteral("The publisher has not written a dataset card.") : readme);
    {   // Markdown paragraphs arrive without spacing between them.
        QTextCursor cursor(readmeText->document());
        cursor.beginEditBlock();
        for (auto block = readmeText->document()->begin(); block.isValid(); block = block.next()) {
            if (block.textList()) continue;
            auto format = block.blockFormat();
            format.setBottomMargin(std::max<qreal>(format.bottomMargin(), 12));
            cursor.setPosition(block.position());
            cursor.setBlockFormat(format);
        }
        cursor.endEditBlock();
    }
    connect(readmeText, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
        if (url.scheme() == "https" || url.scheme() == "http") QDesktopServices::openUrl(url);
    });
    card->addWidget(readmeText);
    overview->addWidget(card->parentWidget());
    overview->addStretch();

    const auto rowsData = data.value("rows").toArray();
    const auto columns = data.value("columns").toArray();
    auto *rowPage = tab("First rows");
    auto *rowBody = surface(rowPage->parentWidget());
    rowBody->addWidget(label(rowsData.isEmpty() ? (viewerError.isEmpty() ? QStringLiteral("No rows to show.") : viewerError)
                             : rowsData.size() == 1 ? QString("The first row of the %1 split, shortened.").arg(splitName)
                                                    : QString("The first %1 rows of the %2 split, shortened.").arg(rowsData.size()).arg(splitName),
                             "hubMeta", rowBody->parentWidget()));
    if (!rowsData.isEmpty()) {
        QStringList headers;
        for (const auto &column : columns) headers << column.toObject().value("name").toString();
        if (headers.isEmpty()) headers = rowsData.first().toObject().keys();
        auto *rowTable = table(headers, rowBody->parentWidget());
        rowTable->setObjectName("datasetRowTable");
        rowTable->setRowCount(rowsData.size());
        for (int row = 0; row < rowsData.size(); ++row) {
            const auto values = rowsData[row].toObject();
            for (int column = 0; column < headers.size(); ++column) {
                auto *item = new QTableWidgetItem(values.value(headers[column]).toString());
                item->setToolTip(values.value(headers[column]).toString());
                rowTable->setItem(row, column, item);
            }
        }
        rowTable->resizeRowsToContents();
        rowBody->addWidget(rowTable, 1);
    }
    rowPage->addWidget(rowBody->parentWidget());
    rowPage->addStretch();

    auto *structure = tab("Splits && columns");
    auto fixedTable = [](QTableWidget *table) {
        table->setMinimumHeight(0);
        table->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        table->resizeRowsToContents();
        table->setFixedHeight(table->horizontalHeader()->sizeHint().height() + table->verticalHeader()->length() + 4);
    };
    auto *splitBody = surface(structure->parentWidget(), "Subsets and splits");
    splitBody->addWidget(label(splits.isEmpty() ? (viewerError.isEmpty() ? QStringLiteral("No splits reported.") : viewerError)
                                                : "A download takes one subset and split. Sizes are for Hugging Face’s Parquet copy.",
                               "hubMeta", splitBody->parentWidget()));
    if (!splits.isEmpty()) {
        auto *splitTable = table({"Subset", "Split", "Rows", "Download size"}, splitBody->parentWidget());
        splitTable->setObjectName("datasetSplitTable");
        splitTable->setRowCount(splits.size());
        for (int row = 0; row < splits.size(); ++row) {
            const auto split = splits[row].toObject();
            splitTable->setItem(row, 0, new QTableWidgetItem(split.value("config").toString()));
            splitTable->setItem(row, 1, new QTableWidgetItem(split.value("split").toString()));
            const double count = split.value("rows").toDouble();
            splitTable->setItem(row, 2, new QTableWidgetItem(count > 0 ? QLocale().toString(qint64(count)) : QStringLiteral("—")));
            splitTable->setItem(row, 3, new QTableWidgetItem(split.value("bytes").toDouble() > 0 ? sizeText(split.value("bytes").toDouble()) : QStringLiteral("—")));
        }
        fixedTable(splitTable);
        splitBody->addWidget(splitTable);
    }
    structure->addWidget(splitBody->parentWidget());
    auto *columnBody = surface(structure->parentWidget(), "Columns");
    columnBody->addWidget(label(columns.isEmpty() ? (viewerError.isEmpty() ? QStringLiteral("No columns reported.") : viewerError)
                                                  : "As read from the " + splitName + " split.", "hubMeta", columnBody->parentWidget()));
    if (!columns.isEmpty()) {
        auto *columnTable = table({"Column", "Type"}, columnBody->parentWidget());
        columnTable->setObjectName("datasetColumnTable");
        columnTable->setRowCount(columns.size());
        for (int row = 0; row < columns.size(); ++row) {
            columnTable->setItem(row, 0, new QTableWidgetItem(columns[row].toObject().value("name").toString()));
            columnTable->setItem(row, 1, new QTableWidgetItem(columns[row].toObject().value("type").toString()));
        }
        fixedTable(columnTable);
        columnBody->addWidget(columnTable);
    }
    structure->addWidget(columnBody->parentWidget());
    structure->addStretch();
    m_tabs->setCurrentIndex(qBound(0, previousTab, m_tabs->count() - 1));
    connect(m_tabs, &QTabWidget::currentChanged, m_tabs, [tabs = m_tabs] { tabs->updateGeometry(); });
    m_detailColumns->addWidget(m_tabs, 1);

    m_rail = new QWidget(m_details);
    m_rail->setMinimumWidth(292);
    auto *rail = new QVBoxLayout(m_rail);
    rail->setContentsMargins(0, 0, 0, 0);
    rail->setSpacing(18);
    const auto fit = trainingFit(data);
    auto *training = surface(m_rail, "For training");
    auto *fitHeadline = label(fit.headline, "datasetFitStatus", training->parentWidget());
    setTone(fitHeadline, fit.state);
    training->addWidget(fitHeadline);
    training->addWidget(label(fit.body, "hubCardDescription", training->parentWidget()));
    QJsonArray samples;
    for (const auto &sample : data.value("samples").toArray()) if (samples.size() < 2) samples.append(sample);
    if (!samples.isEmpty()) {
        training->addWidget(label("The first rows become", "hubSmallMeta", training->parentWidget()));
        training->addWidget(label(DatasetImportDialog::samplesText(samples), "datasetImportPreview", training->parentWidget()));
    }
    rail->addWidget(training->parentWidget());
    auto *facts = surface(m_rail, "Details");
    for (const auto &entry : QList<QPair<QString, QString>>{
             {"Publisher", known(data.value("author").toString())},
             {"Tasks", listText(labels(data.value("tasks")), 2)},
             {"Languages", listText(labels(data.value("languages")), 3)},
             {"Size", data.value("size_category").toString().isEmpty() ? QStringLiteral("Not reported") : rowRange(data.value("size_category").toString()) + " rows"},
             {"Formats", listText(labels(data.value("formats")), 2)},
             {"Files", data.value("file_count").toInt() > 0 ? QLocale().toString(data.value("file_count").toInt()) : QStringLiteral("Not reported")},
             {"Storage", sizeText(data.value("storage_bytes").toDouble())},
             {"Updated", dateText(data.value("last_modified").toString())},
             {"Likes", countLabel(data.value("likes").toDouble())}})
        if (entry.second != "Not reported") addSpec(facts, entry.first, entry.second);   // only what the publisher reports
    rail->addWidget(facts->parentWidget());
    rail->addStretch();
    m_detailColumns->addWidget(m_rail, 0, Qt::AlignTop);
    m_detailLayout->addLayout(m_detailColumns, 1);
    updateColumns();
}

void DatasetHubView::renderDownloads() {
    if (!m_downloads) return;
    clear(m_downloadsList);
    const auto jobs = m_downloads->jobs();
    for (const auto &job : jobs) {
        const auto id = job.value("id").toString();
        auto *row = new QFrame(m_downloadsBox);
        row->setObjectName("hubDownloadStrip");
        auto *line = new QHBoxLayout(row);
        line->setContentsMargins(14, 10, 14, 10);
        line->setSpacing(12);
        auto *texts = new QVBoxLayout;
        texts->setSpacing(2);
        const auto split = job.value("config").toString() == "default" ? job.value("split").toString()
                                                                       : job.value("config").toString() + " / " + job.value("split").toString();
        texts->addWidget(label(job.value("repo").toString() + " · " + split, "hubSmallTitle", row));
        auto *detail = label(DatasetDownloads::progressText(job), "hubMeta", row);
        detail->setObjectName("datasetDownloadDetail");
        texts->addWidget(detail);
        line->addLayout(texts, 2);
        const bool active = DatasetDownloads::isActive(job);
        if (active) {
            auto *bar = new ProgressBar(row);
            bar->setRange(0, 100);
            bar->setValue(DatasetDownloads::percent(job));
            bar->setTextVisible(false);
            bar->setFixedHeight(5);
            line->addWidget(bar, 1);
        }
        auto *action = new Button(active ? "Cancel" : "Dismiss", row);
        action->setAccessibleName((active ? "Cancel " : "Dismiss ") + job.value("repo").toString());
        connect(action, &QPushButton::clicked, this, [this, id, active] {
            if (!m_downloads) return;
            if (active) m_downloads->cancel(id); else m_downloads->forget(id);
        });
        line->addWidget(action);
        m_downloadsList->addWidget(row);
    }
    m_downloadsBox->setVisible(!jobs.isEmpty());
}

void DatasetHubView::refreshLocal() {
    if (!m_client || !m_client->isReady()) return;
    QPointer<DatasetHubView> self(this);
    m_client->get("/datasets", [self](int code, const QJsonDocument &doc) {
        if (!self || code != 200 || !doc.isArray()) return;
        self->m_localDatasets = doc.array();
        self->renderLocal();
    });
}

void DatasetHubView::renderLocal() {
    clear(m_localList);
    const auto &datasets = m_localDatasets;
    m_localEmpty->setVisible(datasets.isEmpty());
    m_localCount->setText(datasets.isEmpty() ? QString() : countOf(datasets.size(), "dataset") + " ready for training");
    if (auto *tab = m_views->button(1)) tab->setText(datasets.isEmpty() ? QStringLiteral("Your datasets") : QString("Your datasets · %1").arg(datasets.size()));
    // Hub downloads are marked on the cards and the dataset page ("hf:<org>/<name>/<subset>/<split>").
    QSet<QString> repos;
    for (const auto &value : datasets) {
        const auto source = value.toObject().value("source").toString();
        if (source.startsWith("hf:")) repos.insert(source.mid(3).section('/', 0, 1).toLower());
    }
    if (repos != m_localRepos) {
        m_localRepos = repos;
        renderResults();
        if (showingDetails() && !m_detailLoading) renderDetails();
    }
    for (const auto &value : datasets) {
        const auto record = value.toObject();
        const auto id = record.value("id").toString(), name = record.value("name").toString();
        const auto source = record.value("source").toString();
        auto *row = new QFrame(m_local);
        row->setObjectName("datasetLocalRow");
        auto *line = new QHBoxLayout(row);
        line->setContentsMargins(16, 12, 16, 12);
        line->setSpacing(12);
        line->addWidget(icon(source.startsWith("hf:") ? "download" : "database", row, 16), 0, Qt::AlignVCenter);
        auto *texts = new QVBoxLayout;
        texts->setSpacing(3);
        texts->addWidget(label(name, "hubSmallTitle", row));
        QString origin = "Imported file";
        if (Linked::isLinked(record)) origin = Linked::label(record);
        else if (source.startsWith("hf:")) origin = "Hugging Face · " + source.mid(3);
        else if (source == "upload") origin = "Pasted text";
        else if (source == "blueprint") origin = "Saved by a Blueprint";
        else if (!source.isEmpty()) origin = source.section('/', -1).section('\\', -1);
        QStringList facts{countOf(record.value("rows").toInt(), "row")};
        const double kb = record.value("size_kb").toDouble();
        if (kb > 0) facts << QLocale().formattedDataSize(qint64(kb * 1024), 1, QLocale::DataSizeTraditionalFormat);
        facts << origin;
        const auto created = QDateTime::fromString(record.value("created_at").toString(), Qt::ISODate);
        if (created.isValid()) facts << "added " + QLocale().toString(created.toLocalTime().date(), QLocale::ShortFormat);
        auto *meta = label(facts.join("  ·  "), "hubMeta", row);
        meta->setToolTip(source);
        texts->addWidget(meta);
        line->addLayout(texts, 1);
        if (source.startsWith("hf:")) {
            const auto repo = source.mid(3).section('/', 0, 1);
            auto *view = new Button("View on Hub", row);
            view->setFlat(true);
            view->setObjectName("hubViewDetails");
            view->setAccessibleName("View " + repo);
            connect(view, &QPushButton::clicked, this, [this, repo] { openDetails(repo); });
            line->addWidget(view);
        }
        const QString linkedFolder = Linked::isLinked(record) ? Linked::shortPath(Linked::folderOf(record)) : QString();
        auto *remove = new Button(linkedFolder.isEmpty() ? "Delete" : "Remove", row);
        remove->setObjectName("datasetDelete");
        remove->setAccessibleName((linkedFolder.isEmpty() ? "Delete " : "Remove ") + name);
        connect(remove, &QPushButton::clicked, this, [this, id, name, linkedFolder] { deleteDataset(id, name, linkedFolder); });
        line->addWidget(remove);
        m_localList->addWidget(row);
    }
}

void DatasetHubView::deleteDataset(const QString &id, const QString &name, const QString &linkedFolder) {
    if (!m_client) return;
    if (!linkedFolder.isEmpty()) {
        if (!Ui::confirmRemoval(window(), "Remove dataset",
                                QString("Remove “%1” from your datasets?\n\nThe file stays in %2, and later scans "
                                        "leave it out.").arg(name, linkedFolder), "Remove"))
            return;
    } else if (!Ui::confirmRemoval(window(), "Delete dataset",
                            QString("Delete “%1”? Runs that used it keep their results, but it can no longer be "
                                    "chosen for training. This cannot be undone.").arg(name)))
        return;
    QPointer<DatasetHubView> self(this);
    m_client->remove("/datasets/" + id, [self, name](int code, const QJsonDocument &doc) {
        if (!self) return;
        if (code != 204 && code != 200) {
            Ui::showNotice(self->window(), "Could not delete", "“" + name + "”: " + DatasetDownloads::errorText(code, doc));
            return;
        }
        self->refreshLocal();
        emit self->datasetsChanged();
    });
}
