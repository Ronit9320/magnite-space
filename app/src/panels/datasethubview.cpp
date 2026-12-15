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
#include <algorithm>
#include <QDateTime>
#include <QDesktopServices>
#include <QFrame>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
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
constexpr int NarrowPage = 900;
constexpr int PageSize = 24;      // datasets per search page; Load more asks for the next   // below this the page's side panel moves under the tabs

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

QString languageName(const QString &code) {
    const QLocale locale(code);
    if (locale.language() == QLocale::C || locale.language() == QLocale::AnyLanguage) return code;
    return QLocale::languageToString(locale.language());
}

QStringList languageNames(const QJsonArray &codes) {
    QStringList names;
    for (const auto &value : codes) names << languageName(value.toString());
    return names;
}

// A card names one or two languages; a multilingual dataset says how many.
QString languagesText(const QJsonArray &languages) {
    if (languages.isEmpty()) return QStringLiteral("Not reported");
    if (languages.size() > 2) return QString("%1 languages").arg(languages.size());
    return languageNames(languages).join(", ");
}

// What a row trains as, from its columns (the backend's column_format).
QString formatName(const QString &format) {
    if (format == "chat") return QStringLiteral("Chat conversations");
    if (format == "instruction") return QStringLiteral("Instruction pairs");
    if (format == "text") return QStringLiteral("Plain text");
    if (format == "other") return QStringLiteral("Other columns");
    return {};
}

QString formatNote(const QString &format) {
    if (format == "chat") return QStringLiteral("A list of messages in each row");
    if (format == "instruction") return QStringLiteral("A prompt and a reply in each row");
    if (format == "text") return QStringLiteral("One text in each row");
    if (format == "other") return QStringLiteral("Choose the columns when downloading");
    return QStringLiteral("Columns not reported");
}

// "cc-by-nc-sa-4.0" reads as "CC BY-NC-SA 4.0".
QString licenseName(const QString &id) {
    static const QHash<QString, QString> names{
        {"mit", "MIT"}, {"apache-2.0", "Apache 2.0"}, {"odc-by", "ODC-By"}, {"odbl", "ODbL"}, {"cc0-1.0", "CC0 1.0"},
        {"other", "Custom terms"}, {"unknown", "Unknown"}, {"openrail", "OpenRAIL"}, {"gpl-3.0", "GPL 3.0"},
        {"bsd-3-clause", "BSD 3-Clause"}, {"cdla-sharing-1.0", "CDLA Sharing 1.0"},
        {"cdla-permissive-2.0", "CDLA Permissive 2.0"}, {"llama2", "Llama 2"}, {"llama3", "Llama 3"}};
    if (id.isEmpty()) return {};
    if (names.contains(id)) return names.value(id);
    if (id.startsWith("cc-")) {
        auto parts = id.mid(3).split('-');
        const QString version = !parts.isEmpty() && parts.last().front().isDigit() ? parts.takeLast() : QString();
        return ("CC " + parts.join('-').toUpper() + " " + version).trimmed();
    }
    return id;
}

QString licenseUse(const QString &id) {
    if (id.contains("-nc")) return QStringLiteral("Non-commercial use only");
    if (id.contains("-nd")) return QStringLiteral("No changed copies may be shared");
    if (id.contains("-sa") || id.startsWith("gpl") || id == "odbl" || id == "cdla-sharing-1.0")
        return QStringLiteral("Commercial use allowed; share alike");
    if (QStringList{"mit", "apache-2.0", "odc-by", "cc0-1.0", "bsd-3-clause", "cdla-permissive-2.0", "cc-by-4.0", "cc-by-3.0"}.contains(id))
        return QStringLiteral("Commercial use allowed");
    return QStringLiteral("Read the publisher’s terms");
}

// Exact below ten million, then rounded (1.5B).
QString rowsText(double rows) {
    if (rows <= 0) return QStringLiteral("Not reported");
    return rows < 1e7 ? QLocale().toString(qint64(rows)) : number(rows);
}

QString roleName(const QString &role) {
    if (role == "user") return QStringLiteral("User");
    if (role == "assistant") return QStringLiteral("Assistant");
    if (role == "system") return QStringLiteral("System");
    if (role == "tool") return QStringLiteral("Tool");
    return tagLabel(role);
}

QString topicTitle(const QString &topic) {
    if (topic == "uses") return QStringLiteral("What it is for");
    if (topic == "contents") return QStringLiteral("What a row holds");
    if (topic == "creation") return QStringLiteral("How it was made");
    if (topic == "limitations") return QStringLiteral("Limitations and risks");
    if (topic == "license") return QStringLiteral("License terms");
    return tagLabel(topic);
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
        tab->setFocusPolicy(Qt::TabFocus);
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
    connect(searchButton, &QPushButton::clicked, this, [this] { search(); });
    connect(m_search, &QLineEdit::returnPressed, this, [this] { search(); });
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
    m_loadMore = new Button("Load more datasets", m_discover);
    m_loadMore->setObjectName("hubLoadMore");
    m_loadMore->setAccessibleName("Load more datasets");
    m_loadMore->hide();
    connect(m_loadMore, &QPushButton::clicked, this, [this] { search(true); });
    discover->addWidget(m_loadMore, 0, Qt::AlignHCenter);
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

void DatasetHubView::search(bool append) {
    if (!m_client || !m_client->isReady()) { status("Connect to the backend to search datasets.", "warn"); return; }
    if (!append) m_query = m_search->text().trimmed();
    const int generation = ++m_searchGeneration;
    const int offset = append ? m_results.size() : 0;
    m_searching = true;
    if (append) {
        m_loadMore->setEnabled(false);
        m_loadMore->setText("Loading…");
    } else {
        m_resultCount->setText("Searching Hugging Face…");
    }
    status({});
    QUrlQuery params;
    params.addQueryItem("q", m_query);
    params.addQueryItem("limit", QString::number(PageSize));
    if (offset > 0) params.addQueryItem("offset", QString::number(offset));
    QPointer<DatasetHubView> self(this);
    m_client->get("/datasets/hub/search?" + params.toString(QUrl::FullyEncoded), [self, generation, append](int code, const QJsonDocument &doc) {
        if (!self || generation != self->m_searchGeneration) return;
        self->m_searching = false;
        self->m_loadMore->setEnabled(true);
        self->m_loadMore->setText("Load more datasets");
        if (code != 200 || !doc.isArray()) {
            if (!append) self->m_resultCount->clear();
            self->status(DatasetDownloads::errorText(code, doc), "error");
            return;
        }
        const auto page = doc.array();
        if (!append) self->m_results = {};
        const int from = self->m_results.size();
        QSet<QString> shown;
        for (const auto &value : std::as_const(self->m_results)) shown.insert(value.toObject().value("repo").toString());
        for (const auto &value : page)
            if (!shown.contains(value.toObject().value("repo").toString())) self->m_results.append(value);
        // A full page may have more behind it; the Hub serves the first 1,000 of a search.
        self->m_hasMore = page.size() == PageSize && self->m_results.size() + PageSize <= 1000;
        self->renderResults(from);
    });
}

void DatasetHubView::renderResults(int from) {
    if (from == 0) clear(m_flow);
    const int count = m_results.size();
    if (!m_searching)
        m_resultCount->setText(count == 0 ? (m_query.isEmpty() ? QStringLiteral("No datasets found.") : "No datasets match “" + m_query + "”. Try other words, or an exact org/name.")
                               : countOf(count, "dataset") + (m_hasMore ? QStringLiteral(" shown") : QString()) + (m_query.isEmpty() ? QStringLiteral(" · Popular for fine-tuning; web-scale pre-training corpora are left out until you search")
                                                                                 : " · “" + m_query + "”"));
    for (int index = from; index < count; ++index) {
        const auto item = m_results[index].toObject();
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
        if (downloaded(repo)) top->addWidget(pill("Downloaded", card, "hubLocalPill"));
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
        auto *description = label(summary.isEmpty() ? QStringLiteral("The dataset card has no description.") : clip(summary, 170),
                                  "hubCardDescription", card);
        description->setProperty("unknown", summary.isEmpty());
        description->setMinimumHeight(34);
        if (summary.size() > 170) description->setToolTip(summary);
        body->addWidget(description);
        const auto license = item.value("license").toString();
        QStringList tags{formatName(item.value("format").toString())};
        tags << labels(item.value("tasks")).mid(0, 1) << licenseName(license);
        if (license.contains("-nc")) tags << "Non-commercial";
        addPills(body, tags);

        // Exact counts when the card has them, the Hub's size band when it does not.
        const double rows = item.value("row_count").toDouble();
        const double bytes = item.value("download_bytes").toDouble();
        auto *metrics = new QHBoxLayout;
        for (const auto &metric : QList<std::array<QString, 3>>{
                 {item.value("row_count_split").toString() == "train" ? QStringLiteral("Train rows") : QStringLiteral("Rows"),
                  rows > 0 ? rowsText(rows) : rowRange(item.value("size_category").toString()),
                  rows > 0 ? QLocale().toString(qint64(rows)) + " rows" : QStringLiteral("The Hub's size band")},
                 {"Download", bytes > 0 ? sizeText(bytes) : QStringLiteral("Not reported"), "Download size the dataset card reports"},
                 {"Language", languagesText(item.value("languages").toArray()), languageNames(item.value("languages").toArray()).join(", ")}}) {
            auto *column = new QVBoxLayout;
            column->setSpacing(6);
            column->addWidget(label(metric[0], "hubSmallMeta", card));
            const bool unknown = metric[1] == "Not reported";
            auto *value = label(unknown ? QStringLiteral("—") : metric[1], "hubCardValue", card);
            value->setProperty("unknown", unknown);
            if (!unknown) value->setToolTip(metric[2]);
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
        QStringList usage{countLabel(item.value("downloads").toDouble()) + " downloads", countLabel(item.value("likes").toDouble()) + " likes"};
        if (dateText(item.value("last_modified").toString()) != "Not reported") usage << "Updated " + dateText(item.value("last_modified").toString());
        footer->addWidget(label(usage.join("  ·  "), "hubSmallMeta", card), 1);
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
    m_loadMore->setVisible(m_hasMore && count > 0);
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

    const auto format = data.value("format").toString();
    const auto license = data.value("license").toString();
    const auto splits = data.value("splits").toArray();
    const auto viewerError = data.value("viewer_error").toString();
    const auto previewSplit = data.value("preview_split").toObject();
    const QString splitName = previewSplit.isEmpty() ? QString()
        : (previewSplit.value("config").toString() == "default" ? QString() : previewSplit.value("config").toString() + " / ") + previewSplit.value("split").toString();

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
    QStringList tags{formatName(format)};
    tags << labels(data.value("tasks")).mid(0, 3);
    if (license.contains("-nc")) tags << "Non-commercial";
    if (data.value("gated").toBool()) tags << "Needs access";
    addPills(identity, tags);
    // The card's own links, as one small line of text links under the tags.
    QList<QPair<QString, QString>> links;
    for (const auto &value : data.value("links").toArray())
        links << qMakePair(value.toObject().value("label").toString(), value.toObject().value("url").toString());
    for (const auto &paper : data.value("papers").toArray()) {
        const auto url = "https://arxiv.org/abs/" + paper.toString();
        if (std::none_of(links.cbegin(), links.cend(), [&url](const auto &link) { return link.second == url; }))
            links << qMakePair("Paper, arXiv " + paper.toString(), url);
    }
    if (!links.isEmpty()) {
        QStringList anchors;
        for (const auto &link : links)
            anchors << QString("<a href=\"%1\" style=\"color:%2;\">%3</a>")
                           .arg(link.second.toHtmlEscaped(), Theme::textSecondary(), link.first.toHtmlEscaped());
        auto *linkRow = new QLabel(anchors.join(QString("&nbsp;&nbsp;·&nbsp;&nbsp;")), identityBody);
        linkRow->setObjectName("datasetLinks");
        linkRow->setTextFormat(Qt::RichText);
        linkRow->setWordWrap(true);
        linkRow->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
        linkRow->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        linkRow->setAccessibleName("Links from the dataset card");
        connect(linkRow, &QLabel::linkActivated, this, [](const QString &url) {
            const QUrl target(url);
            if (target.scheme() == "https" || target.scheme() == "http") QDesktopServices::openUrl(target);
        });
        identity->addWidget(linkRow);
    }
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
    if (downloaded(repo)) actions->addWidget(pill("In your datasets", m_details, "hubLocalPill"), 0, Qt::AlignHCenter);
    actions->addStretch();
    heading->addLayout(actions);
    m_detailLayout->addLayout(heading);

    // ---- Four facts a training run depends on: how many rows, how big, what shape, what terms.
    QSet<QString> configs;
    for (const auto &value : splits) configs.insert(value.toObject().value("config").toString());
    const double rows = data.value("row_count").toDouble();
    const double bytes = data.value("download_bytes").toDouble();
    const auto rowSplit = data.value("row_count_split").toString();
    const QString spread = splits.isEmpty() ? QStringLiteral("Splits not reported")
        : configs.size() > 1 ? QString("%1 in %2 subsets").arg(countOf(splits.size(), "split")).arg(configs.size())
                             : countOf(splits.size(), "split") + " in all";
    auto *stats = new QFrame(m_details);
    stats->setObjectName("hubStats");
    auto *statRow = new QHBoxLayout(stats);
    statRow->setContentsMargins(0, 0, 0, 0);
    statRow->setSpacing(0);
    for (const auto &entry : QList<std::array<QString, 3>>{
             {rowSplit.isEmpty() || rowSplit == "all" ? QStringLiteral("Rows") : "Rows in " + rowSplit,
              rows > 0 ? rowsText(rows) : rowRange(data.value("size_category").toString()), spread},
             {"Download size", bytes > 0 ? sizeText(bytes) : QStringLiteral("Not reported"),
              rowSplit.isEmpty() || rowSplit == "all" ? QStringLiteral("As the dataset card reports it") : "The " + rowSplit + " split, as Parquet"},
             {"Format", formatName(format).isEmpty() ? QStringLiteral("Not reported") : formatName(format), formatNote(format)},
             {"License", licenseName(license).isEmpty() ? QStringLiteral("Not reported") : licenseName(license), licenseUse(license)}}) {
        auto *cell = new QFrame(stats);
        cell->setObjectName("hubStatCell");
        cell->setProperty("first", statRow->count() == 0);
        auto *column = new QVBoxLayout(cell);
        column->setContentsMargins(20, 17, 20, 17);
        column->setSpacing(7);
        column->addWidget(label(entry[0], "hubSmallMeta", cell));
        auto *value = label(entry[1] == "Not reported" ? QStringLiteral("—") : entry[1], "hubStatValue", cell);
        if (entry[0].startsWith("Rows") && rows > 0) value->setToolTip(QLocale().toString(qint64(rows)) + " rows");
        column->addWidget(value);
        column->addWidget(label(entry[2], "hubSmallMeta", cell));
        statRow->addWidget(cell, 1);
    }
    m_detailLayout->addWidget(stats);

    // ---- Tabs on the left, the training fit and facts on the right. Every tab grows to its
    // content: the page scrolls, never a box inside it.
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
    auto paragraph = [](const QString &text, QWidget *parent) {
        auto *widget = label(text, "datasetProse", parent);
        widget->setTextInteractionFlags(Qt::TextSelectableByMouse);
        return widget;
    };

    // Overview: the card's own words, sorted into what it is, what it is for, what a row holds,
    // how it was made and its limits; then its links.
    auto *overview = tab("Overview");
    auto *about = surface(overview->parentWidget(), "About this dataset");
    const auto aboutText = data.value("about").toArray();
    if (aboutText.isEmpty()) {
        auto *none = label("The publisher has not described this dataset. The first rows and the columns show what it holds.",
                           "hubMeta", about->parentWidget());
        about->addWidget(none);
    }
    for (const auto &text : aboutText) about->addWidget(paragraph(text.toString(), about->parentWidget()));
    overview->addWidget(about->parentWidget());
    for (const auto &value : data.value("sections").toArray()) {
        const auto section = value.toObject();
        auto *body = surface(overview->parentWidget(), topicTitle(section.value("topic").toString()));
        body->parentWidget()->setProperty("datasetTopic", section.value("topic").toString());
        for (const auto &text : section.value("paragraphs").toArray()) body->addWidget(paragraph(text.toString(), body->parentWidget()));
        overview->addWidget(body->parentWidget());
    }
    overview->addStretch();

    // First rows: each row as a record, a chat as its turns, so long text and conversations read
    // in full instead of being squeezed into table cells.
    const auto examples = data.value("examples").toArray();
    auto *rowPage = tab("First rows");
    rowPage->setSpacing(14);
    rowPage->addWidget(label(examples.isEmpty() ? (viewerError.isEmpty() ? QStringLiteral("Hugging Face returned no rows for this dataset.") : viewerError)
                             : QString("The first %1 of the %2 split, as Hugging Face's viewer returns them. Long values are shortened.")
                                   .arg(countOf(examples.size(), "row"), splitName),
                             "hubMeta", rowPage->parentWidget()));
    for (int index = 0; index < examples.size(); ++index) {
        auto *record = surface(rowPage->parentWidget(), QString("Row %1").arg(index + 1));
        record->parentWidget()->setProperty("datasetExample", index);
        record->setSpacing(6);
        const auto fields = examples[index].toArray();
        constexpr int MostFields = 10;
        for (int column = 0; column < fields.size() && column < MostFields; ++column) {
            const auto field = fields[column].toObject();
            if (column > 0) record->addSpacing(8);
            record->addWidget(label(field.value("name").toString(), "datasetFieldName", record->parentWidget()));
            const auto kind = field.value("kind").toString();
            if (kind == "chat") {
                for (const auto &turnValue : field.value("turns").toArray()) {
                    const auto turn = turnValue.toObject();
                    auto *box = new QFrame(record->parentWidget());
                    box->setObjectName("datasetTurn");
                    auto *turnLayout = new QVBoxLayout(box);
                    turnLayout->setContentsMargins(12, 2, 0, 2);
                    turnLayout->setSpacing(3);
                    turnLayout->addWidget(label(roleName(turn.value("role").toString()), "datasetTurnRole", box));
                    turnLayout->addWidget(paragraph(turn.value("content").toString(), box));
                    record->addWidget(box);
                }
                if (const int more = field.value("more").toInt(); more > 0)
                    record->addWidget(label("and " + countOf(more, "more turn"), "hubSmallMeta", record->parentWidget()));
                continue;
            }
            const auto text = field.value("text").toString();
            auto *value = paragraph(text.isEmpty() ? QStringLiteral("Empty") : text, record->parentWidget());
            value->setObjectName(kind == "value" ? "datasetFieldCode" : "datasetProse");
            value->setProperty("unknown", text.isEmpty());
            record->addWidget(value);
        }
        if (fields.size() > MostFields)
            record->addWidget(label("and " + countOf(fields.size() - MostFields, "more column"), "hubSmallMeta", record->parentWidget()));
        rowPage->addWidget(record->parentWidget());
    }
    rowPage->addStretch();

    // Splits and columns: tables sized to their rows, so the page scrolls them.
    auto *structure = tab("Splits && columns");
    auto fixedTable = [](QTableWidget *table) {
        table->setMinimumHeight(0);
        table->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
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
    const auto columns = data.value("columns").toArray();
    const auto firstRow = examples.isEmpty() ? QJsonArray() : examples.first().toArray();
    auto *columnBody = surface(structure->parentWidget(), "Columns");
    columnBody->addWidget(label(columns.isEmpty() ? (viewerError.isEmpty() ? QStringLiteral("No columns reported.") : viewerError)
                                                  : "As read from the " + splitName + " split, with the first row's value.", "hubMeta", columnBody->parentWidget()));
    if (!columns.isEmpty()) {
        auto *columnTable = table({"Column", "Type", "First row"}, columnBody->parentWidget());
        columnTable->setObjectName("datasetColumnTable");
        columnTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        columnTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        columnTable->setRowCount(columns.size());
        for (int row = 0; row < columns.size(); ++row) {
            const auto column = columns[row].toObject();
            columnTable->setItem(row, 0, new QTableWidgetItem(column.value("name").toString()));
            columnTable->setItem(row, 1, new QTableWidgetItem(column.value("type").toString()));
            QString example;
            for (const auto &value : firstRow) {
                const auto field = value.toObject();
                if (field.value("name").toString() != column.value("name").toString()) continue;
                example = field.value("kind").toString() == "chat" ? countOf(field.value("turns").toArray().size() + field.value("more").toInt(), "turn")
                                                                    : field.value("text").toString().simplified();
            }
            auto *item = new QTableWidgetItem(clip(example, 90));
            item->setToolTip(clip(example, 600));
            columnTable->setItem(row, 2, item);
        }
        fixedTable(columnTable);
        columnBody->addWidget(columnTable);
    }
    structure->addWidget(columnBody->parentWidget());
    structure->addStretch();

    // The publisher's full card, last: the Overview already holds the parts worth reading.
    auto *cardPage = tab("Dataset card");
    auto *card = surface(cardPage->parentWidget());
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
            auto blockFormat = block.blockFormat();
            blockFormat.setBottomMargin(std::max<qreal>(blockFormat.bottomMargin(), 12));
            cursor.setPosition(block.position());
            cursor.setBlockFormat(blockFormat);
        }
        cursor.endEditBlock();
    }
    connect(readmeText, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
        if (url.scheme() == "https" || url.scheme() == "http") QDesktopServices::openUrl(url);
    });
    card->addWidget(readmeText);
    cardPage->addWidget(card->parentWidget());
    cardPage->addStretch();

    m_tabs->setCurrentIndex(qBound(0, previousTab, m_tabs->count() - 1));
    // A tab opened from further down the page starts at its top, under the tab bar.
    connect(m_tabs, &QTabWidget::currentChanged, m_tabs, [tabs = m_tabs] {
        tabs->updateGeometry();
        QScrollArea *page = nullptr;
        for (auto *widget = tabs->parentWidget(); widget && !page; widget = widget->parentWidget())
            if (auto *area = qobject_cast<QScrollArea *>(widget); area && area->widget() && area->widget()->isAncestorOf(tabs)) page = area;
        if (!page) return;
        const int top = tabs->mapTo(page->widget(), QPoint(0, 0)).y();
        if (page->verticalScrollBar()->value() > top) page->verticalScrollBar()->setValue(top);
    });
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
        training->addWidget(label(data.value("needs_mapping").toBool() ? "With the suggested columns, the first rows become" : "The first rows become",
                                  "hubSmallMeta", training->parentWidget()));
        training->addWidget(label(DatasetImportDialog::samplesText(samples), "datasetImportPreview", training->parentWidget()));
    }
    rail->addWidget(training->parentWidget());
    auto *facts = surface(m_rail, "Details");
    QStringList annotations;
    for (const auto &value : data.value("annotations").toArray())
        if (value.toString() != "no-annotation") annotations << tagLabel(value.toString());
    QStringList sources;
    for (const auto &value : data.value("sources").toArray()) sources << value.toString().section(':', -1);
    if (sources.isEmpty() && data.value("original").toBool()) sources << "Original data";
    const auto languages = languageNames(data.value("languages").toArray());
    for (const auto &entry : QList<QPair<QString, QString>>{
             {"Publisher", known(data.value("author").toString())},
             {"Tasks", listText(labels(data.value("tasks")), 2)},
             {"Languages", languages.size() > 3 ? QString("%1 languages").arg(languages.size()) : listText(languages, 3)},
             {"Annotated by", listText(annotations, 2)},
             {"Built from", listText(sources, 2)},
             {"Subsets", data.value("subsets").toInt() > 1 ? QLocale().toString(data.value("subsets").toInt()) : QStringLiteral("Not reported")},
             {"Files", data.value("file_count").toInt() > 0 ? QLocale().toString(data.value("file_count").toInt()) : QStringLiteral("Not reported")},
             {"Repository size", sizeText(data.value("storage_bytes").toDouble())},
             {"Created", dateText(data.value("created").toString())},
             {"Updated", dateText(data.value("last_modified").toString())},
             {"Downloads", countLabel(data.value("downloads").toDouble()) + " last month"},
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
