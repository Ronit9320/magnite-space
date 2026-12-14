#include "panels/datasethubview.h"

#include "backend_client.h"
#include "dataset_downloads.h"
#include "panels/datasetimportdialog.h"
#include "panels/hubui.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/button.h"
#include "widgets/clicksurface.h"
#include "widgets/confirmation.h"
#include "widgets/flowlayout.h"
#include "widgets/progressbar.h"
#include "widgets/tabwidget.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QStyle>
#include <QTabBar>
#include <QTableWidget>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

using namespace HubUi;

namespace {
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
    if (values.size() > most) return values.mid(0, most).join(", ") + QString(" and %1 more").arg(values.size() - most);
    return values.join(", ");
}

QString title(const QJsonObject &dataset) {
    const auto pretty = dataset.value("pretty_name").toString().trimmed();
    return pretty.isEmpty() ? dataset.value("repo").toString().section('/', 1) : pretty;
}

QStringList cardTags(const QJsonObject &dataset) {
    QStringList tags = labels(dataset.value("tasks")).mid(0, 2);
    if (!dataset.value("size_category").toString().isEmpty()) tags << dataset.value("size_category").toString() + " rows";
    const auto languages = dataset.value("languages").toArray();
    if (!languages.isEmpty()) tags << (languages.size() > 2 ? QString("%1 languages").arg(languages.size()) : strings(languages));
    if (!dataset.value("license").toString().isEmpty()) tags << dataset.value("license").toString();
    return tags;
}

// What the first rows become for training: recognised automatically, or the mapping to choose.
QString fitText(const QJsonObject &detail) {
    if (detail.value("columns").toArray().isEmpty()) return {};
    if (!detail.value("needs_mapping").toBool())
        return "Ready to train: Magnite recognises these columns and turns each row into a training sample automatically.";
    const auto suggested = detail.value("suggested").toObject();
    const auto kind = suggested.value("kind").toString();
    QString guess;
    if (kind == "prompt_response") guess = QString("“%1” as the prompt and “%2” as the reply").arg(suggested.value("prompt").toString(), suggested.value("response").toString());
    else if (kind == "messages") guess = QString("the chat in “%1”").arg(suggested.value("messages").toString());
    else if (kind == "text") guess = QString("the text in “%1”").arg(suggested.value("text").toString());
    return "Needs a column choice: these columns are not a format Magnite knows. The download suggests "
           + guess + "; you can change it before downloading.";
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
    layout->addWidget(label("Datasets", "hubPageTitle", m_list));
    layout->addWidget(label("Find training data on Hugging Face. Open a dataset to read its card, splits, columns and "
                            "first rows; a download keeps the subset and split you choose and appears in Training's "
                            "dataset list.", "hubBody", m_list));

    auto *searchRow = new QHBoxLayout;
    m_search = new QLineEdit(m_list);
    m_search->setObjectName("hubSearch");
    m_search->setAccessibleName("Search Hugging Face datasets");
    m_search->setPlaceholderText("Search datasets, e.g. alpaca, ultrachat, or org/name");
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Theme::coloredIcon("search", QColor(Theme::textMuted()), 16), QLineEdit::LeadingPosition);
    auto *searchButton = new Button("Search", m_list);
    searchButton->setObjectName("primaryBtn");
    auto *importFile = new Button("Import a file…", m_list);
    importFile->setObjectName("datasetHubImportFile");
    searchRow->addWidget(m_search, 1);
    searchRow->addWidget(searchButton);
    searchRow->addWidget(importFile);
    layout->addLayout(searchRow);
    connect(searchButton, &QPushButton::clicked, this, &DatasetHubView::search);
    connect(m_search, &QLineEdit::returnPressed, this, &DatasetHubView::search);
    connect(importFile, &QPushButton::clicked, this, [this] {
        auto *dialog = new DatasetImportDialog(m_client, m_downloads, window());
        connect(dialog, &DatasetImportDialog::imported, this, [this] { refreshLocal(); emit datasetsChanged(); });
        dialog->openFile({});
    });

    m_downloadsBox = new QWidget(m_list);
    auto *downloads = new QVBoxLayout(m_downloadsBox);
    downloads->setContentsMargins(0, 0, 0, 0);
    downloads->setSpacing(8);
    downloads->addWidget(label("Downloads", "hubSectionTitle", m_downloadsBox));
    m_downloadsList = new QVBoxLayout;
    m_downloadsList->setSpacing(8);
    downloads->addLayout(m_downloadsList);
    m_downloadsBox->hide();
    layout->addWidget(m_downloadsBox);

    m_resultsTitle = label("Popular for text generation", "hubSectionTitle", m_list);
    layout->addWidget(m_resultsTitle);
    m_status = label({}, "statusLabel", m_list);
    m_status->hide();
    layout->addWidget(m_status);
    m_cardHost = new QWidget(m_list);
    m_flow = new FlowLayout(m_cardHost, 14, 14);
    m_flow->setColumnMinimumWidth(380);
    m_flow->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_cardHost);

    layout->addWidget(label("Your datasets", "hubSectionTitle", m_list));
    m_localEmpty = label("No datasets yet. Download one above or import a file.", "hubMeta", m_list);
    layout->addWidget(m_localEmpty);
    m_localList = new QVBoxLayout;
    m_localList->setSpacing(6);
    layout->addLayout(m_localList);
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

void DatasetHubView::openDownload(const QString &repo) {
    auto *dialog = new DatasetImportDialog(m_client, m_downloads, window());
    connect(dialog, &DatasetImportDialog::imported, this, [this] { refreshLocal(); emit datasetsChanged(); });
    dialog->openHub(repo);
}

bool DatasetHubView::downloaded(const QString &repo) const { return m_localRepos.contains(repo.toLower()); }

bool DatasetHubView::showingDetails() const { return !m_details->isHidden(); }

void DatasetHubView::status(const QString &message, const QString &state) {
    m_status->setText(message);
    m_status->setProperty("state", state);
    m_status->style()->unpolish(m_status);
    m_status->style()->polish(m_status);
    m_status->setVisible(!message.isEmpty());
}

void DatasetHubView::search() {
    if (!m_client || !m_client->isReady()) { status("Connect to the backend to search datasets.", "warn"); return; }
    const auto query = m_search->text().trimmed();
    const int generation = ++m_searchGeneration;
    m_resultsTitle->setText(query.isEmpty() ? "Popular for text generation" : "Results for “" + query + "”");
    status("Searching Hugging Face…");
    QUrlQuery params;
    params.addQueryItem("q", query);
    params.addQueryItem("limit", "24");
    QPointer<DatasetHubView> self(this);
    m_client->get("/datasets/hub/search?" + params.toString(QUrl::FullyEncoded), [self, generation](int code, const QJsonDocument &doc) {
        if (!self || generation != self->m_searchGeneration) return;
        if (code != 200 || !doc.isArray()) {
            self->status(DatasetDownloads::errorText(code, doc), "error");
            return;
        }
        self->status(doc.array().isEmpty() ? "No datasets match. Try other words, or type an exact org/name." : QString(),
                     doc.array().isEmpty() ? "warn" : QString());
        self->m_results = doc.array();
        self->renderResults();
    });
}

void DatasetHubView::renderResults() {
    clear(m_flow);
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
        top->addWidget(publisherRow(item.value("author").toString(repo.section('/', 0, 0)), card), 1);
        if (downloaded(repo)) top->addWidget(pill("✓ Downloaded", card, "hubLocalPill"));
        if (item.value("gated").toBool()) top->addWidget(pill("Needs access", card));
        auto *download = new Button("Download…", card);
        download->setObjectName("datasetHubDownload");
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
        auto *description = label(summary.isEmpty() ? QStringLiteral("No description on the dataset card.") : summary,
                                  "hubCardDescription", card);
        description->setMinimumHeight(34);
        description->setMaximumHeight(description->fontMetrics().lineSpacing() * 3 + 4);   // three lines on a card
        description->setToolTip(summary);
        body->addWidget(description);
        addPills(body, cardTags(item));
        auto *metrics = new QHBoxLayout;
        for (const auto &metric : QList<QPair<QString, QString>>{
                 {"Downloads", countLabel(item.value("downloads").toDouble())},
                 {"Likes", countLabel(item.value("likes").toDouble())},
                 {"Updated", dateText(item.value("last_modified").toString())}}) {
            auto *column = new QVBoxLayout;
            column->setSpacing(6);
            column->addWidget(label(metric.first, "hubSmallMeta", card));
            auto *value = label(metric.second, "hubCardValue", card);
            value->setProperty("unknown", metric.second == "Not reported");
            column->addWidget(value);
            metrics->addLayout(column, 1);
        }
        body->addLayout(metrics);
        m_flow->addWidget(card);
    }
}

void DatasetHubView::openDetails(const QString &repo) {
    if (repo.isEmpty()) return;
    m_detailRepo = repo;
    m_detail = {};
    for (const auto &value : m_results)
        if (value.toObject().value("repo").toString() == repo) m_detail = value.toObject();
    if (m_detail.isEmpty()) m_detail = {{"repo", repo}};
    m_detailError.clear();
    m_detailLoading = true;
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
        self->m_detailLoading = false;
        if (code == 200 && doc.isObject()) self->m_detail = doc.object();
        else self->m_detailError = DatasetDownloads::errorText(code, doc);
        self->renderDetails();
    });
}

void DatasetHubView::backToList() {
    ++m_detailGeneration;
    m_detailRepo.clear();
    m_details->hide();
    m_list->show();
    clear(m_detailLayout);
    m_tabs = nullptr;
    emit pageChanged();
}

void DatasetHubView::renderDetails() {
    const int previousTab = m_tabs ? m_tabs->currentIndex() : 0;
    clear(m_detailLayout);
    m_tabs = nullptr;
    const auto &data = m_detail;
    const auto repo = m_detailRepo;
    auto *back = new Button("← Back to datasets", m_details);
    back->setFlat(true);
    back->setObjectName("hubBack");
    connect(back, &QPushButton::clicked, this, &DatasetHubView::backToList);
    m_detailLayout->addWidget(back, 0, Qt::AlignLeft);

    auto *heading = new QHBoxLayout;
    heading->setSpacing(22);
    auto *identityBody = new QWidget(m_details);
    auto *identity = new QVBoxLayout(identityBody);
    identity->setContentsMargins(0, 0, 0, 0);
    identity->setSpacing(10);
    identity->addWidget(publisherRow(data.value("author").toString(repo.section('/', 0, 0)), identityBody));
    auto *name = label(title(data), "hubDetailTitle", identityBody);
    name->setObjectName("hubDetailTitle");
    name->setAccessibleName("Dataset " + repo);
    identity->addWidget(name);
    if (title(data) != repo.section('/', 1)) identity->addWidget(label(repo, "hubMeta", identityBody));
    const auto summary = data.value("summary").toString();
    if (!summary.isEmpty()) identity->addWidget(label(summary, "hubMeta", identityBody));
    QStringList tags = labels(data.value("tasks")).mid(0, 3);
    const auto languages = data.value("languages").toArray();
    if (!languages.isEmpty()) tags << (languages.size() > 3 ? QString("%1 languages").arg(languages.size()) : strings(languages));
    tags << labels(data.value("modalities")).mid(0, 2);
    if (!data.value("size_category").toString().isEmpty()) tags << data.value("size_category").toString() + " rows";
    if (data.value("gated").toBool()) tags << "Needs access";
    addPills(identity, tags);
    heading->addWidget(identityBody, 1);
    auto *actions = new QVBoxLayout;
    actions->setSpacing(8);
    auto *download = new Button("Download for training…", m_details);
    download->setObjectName("datasetDetailDownload");
    download->setProperty("primary", true);
    connect(download, &QPushButton::clicked, this, [this, repo] { openDownload(repo); });
    actions->addWidget(download);
    auto *page = new Button("Open on Hugging Face", m_details);
    page->setObjectName("datasetDetailPage");
    connect(page, &QPushButton::clicked, this, [repo] { QDesktopServices::openUrl(QUrl("https://huggingface.co/datasets/" + repo)); });
    actions->addWidget(page);
    if (downloaded(repo)) actions->addWidget(pill("✓ In your datasets", m_details, "hubLocalPill"), 0, Qt::AlignLeft);
    actions->addStretch();
    heading->addLayout(actions);
    m_detailLayout->addLayout(heading);

    if (m_detailLoading || !m_detailError.isEmpty()) {
        auto *note = label(m_detailLoading ? "Loading the dataset’s card, splits and first rows…" : m_detailError,
                           "hubCallout", m_details);
        note->setObjectName("datasetDetailNote");
        m_detailLayout->addWidget(note);
        if (!m_detailError.isEmpty()) {
            auto *retry = new Button("Retry", m_details);
            connect(retry, &QPushButton::clicked, this, [this, repo] { openDetails(repo); });
            m_detailLayout->addWidget(retry, 0, Qt::AlignLeft);
        }
        m_detailLayout->addStretch();
        return;
    }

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
    for (const auto &entry : QList<std::array<QString, 3>>{
             {"Rows", rows > 0 ? QLocale().toString(qint64(rows)) : QStringLiteral("Not reported"),
              configs.size() > 1 ? QString("Across %1 subsets").arg(configs.size()) : QString("Across %1").arg(countOf(splits.size(), "split"))},
             {"Download size", sizeText(bytes), "Every split as Parquet"},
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

    m_tabs = new TabWidget(m_details);
    m_tabs->setObjectName("hubDetailTabs");
    m_tabs->setDocumentMode(true);
    m_tabs->tabBar()->setProperty("underline", true);
    m_tabs->tabBar()->setElideMode(Qt::ElideNone);
    auto tab = [this](const QString &name) {
        auto *page = new QWidget(m_tabs);
        auto *layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 18, 0, 0);
        layout->setSpacing(18);
        m_tabs->addTab(page, name);
        return layout;
    };

    // Overview: whether it is ready to train, the publisher's card and a snapshot of facts.
    auto *overview = tab("Overview");
    const auto viewerError = data.value("viewer_error").toString();
    auto *fit = surface(overview->parentWidget(), "For training");
    const auto fitNote = fitText(data);
    fit->addWidget(label(fitNote.isEmpty() ? (viewerError.isEmpty() ? QStringLiteral("Magnite could not read this dataset’s rows.") : viewerError) : fitNote,
                         "hubBody", fit->parentWidget()));
    const auto samples = data.value("samples").toArray();
    if (!samples.isEmpty()) {
        fit->addWidget(label("What the first rows become", "hubSmallTitle", fit->parentWidget()));
        auto *preview = label(DatasetImportDialog::samplesText(samples), "datasetImportPreview", fit->parentWidget());
        fit->addWidget(preview);
    }
    overview->addWidget(fit->parentWidget());
    auto *card = surface(overview->parentWidget(), "Dataset card");
    const auto readme = data.value("readme").toString();
    auto *readmeText = new QLabel(readme.isEmpty() ? QStringLiteral("The publisher has not written a dataset card.") : readme, card->parentWidget());
    readmeText->setObjectName("datasetReadme");
    readmeText->setTextFormat(readme.isEmpty() ? Qt::PlainText : Qt::MarkdownText);
    readmeText->setWordWrap(true);
    readmeText->setOpenExternalLinks(true);
    readmeText->setTextInteractionFlags(Qt::TextBrowserInteraction);
    readmeText->setMinimumWidth(0);
    readmeText->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    card->addWidget(readmeText);
    overview->addWidget(card->parentWidget());
    auto *snapshot = surface(overview->parentWidget(), "Snapshot");
    for (const auto &entry : QList<QPair<QString, QString>>{
             {"Repository", repo}, {"Publisher", known(data.value("author").toString())},
             {"Tasks", listText(labels(data.value("tasks")))}, {"Languages", listText(labels(data.value("languages")), 6)},
             {"Modalities", listText(labels(data.value("modalities")))}, {"File formats", listText(labels(data.value("formats")))},
             {"License", known(data.value("license").toString())}, {"Size", data.value("size_category").toString().isEmpty() ? QStringLiteral("Not reported") : data.value("size_category").toString() + " rows"},
             {"Files in the repository", data.value("file_count").toInt() > 0 ? QLocale().toString(data.value("file_count").toInt()) : QStringLiteral("Not reported")},
             {"Repository storage", sizeText(data.value("storage_bytes").toDouble())},
             {"Created", dateText(data.value("created").toString())}, {"Last updated", dateText(data.value("last_modified").toString())},
             {"Likes", countLabel(data.value("likes").toDouble())}})
        addSpec(snapshot, entry.first, entry.second);
    overview->addWidget(snapshot->parentWidget());
    overview->addStretch();

    // Splits: every subset and split with its rows and download size.
    auto *splitPage = tab("Splits");
    auto *splitBody = surface(splitPage->parentWidget(), "Subsets and splits");
    splitBody->addWidget(label(splits.isEmpty() ? (viewerError.isEmpty() ? QStringLiteral("No splits reported.") : viewerError)
                                                : "A download takes one subset and split. Rows and sizes are as Hugging Face converted them to Parquet.",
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
        splitBody->addWidget(splitTable, 1);
    }
    splitPage->addWidget(splitBody->parentWidget());
    splitPage->addStretch();

    // Columns and first rows of the split a download would take first.
    const auto columns = data.value("columns").toArray();
    const auto previewSplit = data.value("preview_split").toObject();
    const QString splitName = previewSplit.isEmpty() ? QString()
        : (previewSplit.value("config").toString() == "default" ? QString() : previewSplit.value("config").toString() + " / ") + previewSplit.value("split").toString();
    auto *columnPage = tab("Columns");
    auto *columnBody = surface(columnPage->parentWidget(), "Columns");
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
        columnBody->addWidget(columnTable, 1);
    }
    columnPage->addWidget(columnBody->parentWidget());
    columnPage->addStretch();

    const auto rowsData = data.value("rows").toArray();
    auto *rowPage = tab("First rows");
    auto *rowBody = surface(rowPage->parentWidget(), "First rows");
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

    m_tabs->setCurrentIndex(qBound(0, previousTab, m_tabs->count() - 1));
    m_detailLayout->addWidget(m_tabs, 1);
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
        auto *texts = new QVBoxLayout;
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
        self->renderLocal(doc.array());
    });
}

void DatasetHubView::renderLocal(const QJsonArray &datasets) {
    clear(m_localList);
    m_localEmpty->setVisible(datasets.isEmpty());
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
        auto *row = new QFrame(this);
        row->setObjectName("hubDownloadStrip");
        auto *line = new QHBoxLayout(row);
        line->setContentsMargins(14, 8, 14, 8);
        auto *texts = new QVBoxLayout;
        texts->addWidget(label(name, "hubSmallTitle", row));
        QStringList facts{countOf(record.value("rows").toInt(), "row")};
        const double kb = record.value("size_kb").toDouble();
        if (kb > 0) facts << QLocale().formattedDataSize(qint64(kb * 1024), 1, QLocale::DataSizeTraditionalFormat);
        const auto source = record.value("source").toString();
        if (source.startsWith("hf:")) facts << "Hugging Face · " + source.mid(3);
        else if (source == "upload") facts << "pasted";
        else if (!source.isEmpty() && source != "blueprint") facts << source.section('/', -1).section('\\', -1);
        texts->addWidget(label(facts.join(" · "), "hubMeta", row));
        line->addLayout(texts, 1);
        auto *remove = new Button("Delete", row);
        remove->setObjectName("datasetDelete");
        remove->setAccessibleName("Delete " + name);
        connect(remove, &QPushButton::clicked, this, [this, id, name] { deleteDataset(id, name); });
        line->addWidget(remove);
        m_localList->addWidget(row);
    }
}

void DatasetHubView::deleteDataset(const QString &id, const QString &name) {
    if (!m_client) return;
    if (!Ui::confirmRemoval(window(), "Delete dataset",
                            QString("Delete “%1”? Runs that used it keep their results, but it can no longer be "
                                    "chosen for training. This cannot be undone.").arg(name)))
        return;
    QPointer<DatasetHubView> self(this);
    m_client->remove("/datasets/" + id, [self, name](int code, const QJsonDocument &doc) {
        if (!self) return;
        if (code != 204 && code != 200) {
            self->status("Could not delete “" + name + "”: " + DatasetDownloads::errorText(code, doc), "error");
            return;
        }
        self->status("Deleted “" + name + "”.", "ok");
        self->refreshLocal();
        emit self->datasetsChanged();
    });
}
