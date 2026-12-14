#include "panels/datasethubview.h"

#include "backend_client.h"
#include "dataset_downloads.h"
#include "panels/datasetimportdialog.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/button.h"
#include "widgets/confirmation.h"
#include "widgets/flowlayout.h"
#include "widgets/progressbar.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QStyle>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

namespace {
QLabel *label(const QString &text, const char *name, QWidget *parent) {
    auto *widget = new QLabel(text, parent);
    widget->setObjectName(name);
    widget->setTextFormat(Qt::PlainText);
    widget->setWordWrap(true);
    widget->setMinimumWidth(0);
    widget->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return widget;
}

QLabel *pill(const QString &text, QWidget *parent) {
    auto *widget = new QLabel(text, parent);
    widget->setObjectName("hubPill");
    widget->setTextFormat(Qt::PlainText);
    return widget;
}

void clear(QLayout *layout) {
    while (auto *item = layout->takeAt(0)) {
        if (auto *child = item->layout()) clear(child);
        if (auto *widget = item->widget()) { widget->hide(); widget->deleteLater(); }
        delete item;
    }
}

QString compact(double value) {
    if (value >= 1e6) return QString::number(value / 1e6, 'f', value >= 1e7 ? 0 : 1) + "M";
    if (value >= 1e3) return QString::number(value / 1e3, 'f', value >= 1e4 ? 0 : 1) + "K";
    return QString::number(qint64(value));
}
}

DatasetHubView::DatasetHubView(QWidget *parent) : QWidget(parent) {
    setObjectName("datasetHubView");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 16);
    layout->setSpacing(18);
    layout->addWidget(label("Datasets", "hubPageTitle", this));
    layout->addWidget(label("Find training data on Hugging Face. A download keeps the subset and split you choose, "
                            "maps its columns to prompts and replies, and appears in Training's dataset list.",
                            "hubBody", this));

    auto *searchRow = new QHBoxLayout;
    m_search = new QLineEdit(this);
    m_search->setObjectName("hubSearch");
    m_search->setAccessibleName("Search Hugging Face datasets");
    m_search->setPlaceholderText("Search datasets, e.g. alpaca, ultrachat, or org/name");
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Theme::coloredIcon("search", QColor(Theme::textMuted()), 16), QLineEdit::LeadingPosition);
    auto *searchButton = new Button("Search", this);
    searchButton->setObjectName("primaryBtn");
    auto *importFile = new Button("Import a file…", this);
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

    m_downloadsBox = new QWidget(this);
    auto *downloads = new QVBoxLayout(m_downloadsBox);
    downloads->setContentsMargins(0, 0, 0, 0);
    downloads->setSpacing(8);
    downloads->addWidget(label("Downloads", "hubSectionTitle", m_downloadsBox));
    m_downloadsList = new QVBoxLayout;
    m_downloadsList->setSpacing(8);
    downloads->addLayout(m_downloadsList);
    m_downloadsBox->hide();
    layout->addWidget(m_downloadsBox);

    m_resultsTitle = label("Popular for text generation", "hubSectionTitle", this);
    layout->addWidget(m_resultsTitle);
    m_status = label({}, "statusLabel", this);
    m_status->hide();
    layout->addWidget(m_status);
    m_cardHost = new QWidget(this);
    m_flow = new FlowLayout(m_cardHost, 14, 14);
    m_flow->setColumnMinimumWidth(320);
    m_flow->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_cardHost);

    layout->addWidget(label("Your datasets", "hubSectionTitle", this));
    m_localEmpty = label("No datasets yet. Download one above or import a file.", "hubMeta", this);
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
        self->renderResults(doc.array());
    });
}

void DatasetHubView::renderResults(const QJsonArray &results) {
    clear(m_flow);
    for (const auto &value : results) {
        const auto item = value.toObject();
        const auto repo = item.value("repo").toString();
        auto *card = new QFrame(m_cardHost);
        card->setObjectName("datasetHubCard");
        card->setProperty("repo", repo);
        auto *body = new QVBoxLayout(card);
        body->setContentsMargins(16, 14, 16, 12);
        body->setSpacing(8);
        body->addWidget(label(repo.section('/', 0, 0), "hubMeta", card));
        body->addWidget(label(repo.section('/', 1), "hubSmallTitle", card));
        body->addWidget(label(QString("↓ %1 downloads · ♥ %2").arg(compact(item.value("downloads").toDouble()),
                                                                   compact(item.value("likes").toDouble())), "hubMeta", card));
        auto *pills = new QHBoxLayout;
        pills->setSpacing(6);
        if (!item.value("size_category").toString().isEmpty()) pills->addWidget(pill(item.value("size_category").toString() + " rows", card));
        if (!item.value("license").toString().isEmpty()) pills->addWidget(pill(item.value("license").toString(), card));
        if (item.value("gated").toBool()) pills->addWidget(pill("Needs access", card));
        pills->addStretch();
        body->addLayout(pills);
        auto *actions = new QHBoxLayout;
        actions->addStretch();
        auto *download = new Button("Download…", card);
        download->setObjectName("datasetHubDownload");
        download->setAccessibleName("Download " + repo);
        connect(download, &QPushButton::clicked, this, [this, repo] { openDownload(repo); });
        actions->addWidget(download);
        body->addLayout(actions);
        m_flow->addWidget(card);
    }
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
