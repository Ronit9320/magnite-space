#include "panels/datasethubview.h"

#include "backend_client.h"
#include "dataset_downloads.h"
#include "panels/datasetimportdialog.h"
#include "panels/hubdetailpage.h"
#include "panels/hubui.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/panelresizer.h"
#include "widgets/uikit.h"
#include "widgets/button.h"
#include "widgets/clicksurface.h"
#include "widgets/confirmation.h"
#include "widgets/docscontentview.h"
#include "widgets/emptystate.h"
#include "widgets/progressbar.h"
#include "widgets/tabwidget.h"

#include <QKeyEvent>
#include <QTimer>
#include <algorithm>
#include <utility>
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

void setTone(QLabel *label, const QString &state) {
    label->setProperty("state", state);
    label->style()->unpolish(label);
    label->style()->polish(label);
}
}

namespace {
// Column widths follow the font, so the larger interface sizes keep every value whole.
struct DatasetColumns { int shape, rows, size, license, downloads, status; };
// Each column fits its widest value and its small-caps heading (head: the heading font).
DatasetColumns datasetColumns(const QFontMetrics &metrics, const QFontMetrics &head) {
    const auto room = [&](const QString &widest, const QString &heading) {
        return qMax(metrics.horizontalAdvance(widest) + 14, head.horizontalAdvance(heading.toUpper()) + 20);   // headings: letter spacing after the last capital too
    };
    return {room("Chat conversations", "Shape"), room("1,801,350", "Rows"), room("1023.9 MB", "Size"), room("CC BY-NC-SA 4.0", "License"),
            room("Downloads", "Downloads"), room("Ready to train", "Status")};
}

QLabel *cell(const QString &text, int width, QWidget *parent, const QString &style = "hubRowValue") {
    auto *value = label(text, style, parent);
    value->setWordWrap(false);
    value->setFixedWidth(width);
    value->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    value->setProperty("unknown", text == QStringLiteral("—"));
    if (value->fontMetrics().horizontalAdvance(text) > width - 2) {   // a long license elides; its name stays in the tooltip
        value->setToolTip(text);
        value->setText(value->fontMetrics().elidedText(text, Qt::ElideRight, width - 2));
    }
    return value;
}

// One dataset in Discover: the whole row opens it; Enter opens it too, arrows move between rows.
class DatasetRow : public QFrame {
public:
    DatasetRow(std::function<void()> open, QWidget *parent) : QFrame(parent), m_open(std::move(open)) {
        setObjectName("datasetHubRow");
        setFocusPolicy(Qt::StrongFocus);
        ClickSurface::install(this, m_open);
    }
protected:
    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) { m_open(); return; }
        if (event->key() == Qt::Key_Down || event->key() == Qt::Key_Up) {
            QList<QFrame *> shown;
            for (auto *row : parentWidget()->findChildren<QFrame *>("datasetHubRow", Qt::FindDirectChildrenOnly)) if (!row->isHidden()) shown << row;
            std::sort(shown.begin(), shown.end(), [](QWidget *a, QWidget *b) { return a->y() < b->y(); });
            const int at = shown.indexOf(this) + (event->key() == Qt::Key_Down ? 1 : -1);
            if (at >= 0 && at < shown.size()) shown[at]->setFocus(Qt::TabFocusReason);
            return;
        }
        QFrame::keyPressEvent(event);
    }
private:
    std::function<void()> m_open;
};

// Whether a row trains as it is, from the backend's column_format.
QString readiness(const QString &format) {
    if (format == "chat" || format == "instruction" || format == "text") return QStringLiteral("Ready to train");
    if (format == "other") return QStringLiteral("Needs columns");
    return QStringLiteral("—");
}

bool commercialUse(const QString &license) { return licenseUse(license).startsWith("Commercial use allowed"); }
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
    m_detailLayout->setContentsMargins(0, 0, 0, 0);
    m_detailLayout->setSpacing(0);

    auto *layout = new QVBoxLayout(m_list);
    layout->setContentsMargins(0, 0, 0, 16);
    layout->setSpacing(12);

    // Downloads run above the list, like the model download strip.
    m_downloadsBox = new QWidget(m_list);
    m_downloadsList = new QVBoxLayout(m_downloadsBox);
    m_downloadsList->setContentsMargins(24, 0, 24, 0);
    m_downloadsList->setSpacing(8);
    m_downloadsBox->hide();
    layout->addWidget(m_downloadsBox);

    m_discover = new QWidget(m_list);
    auto *discover = new QVBoxLayout(m_discover);
    discover->setContentsMargins(0, 0, 0, 0);
    discover->setSpacing(0);
    m_search = new QLineEdit(m_discover);
    m_search->setObjectName("datasetSearch");
    m_search->setAccessibleName("Search Hugging Face datasets");
    m_search->setPlaceholderText("Search datasets: alpaca, ultrachat, support…");
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Theme::coloredIcon("search", QColor(Theme::textMuted()), 16), QLineEdit::LeadingPosition);
    {
        auto *searchRow = new QHBoxLayout;
        searchRow->setContentsMargins(24, 0, 24, 0);
        searchRow->addWidget(m_search);
        discover->addLayout(searchRow);
    }
    discover->addSpacing(10);
    m_searchDelay = new QTimer(this);
    m_searchDelay->setSingleShot(true);
    m_searchDelay->setInterval(300);
    connect(m_searchDelay, &QTimer::timeout, this, [this] { search(); });
    connect(m_search, &QLineEdit::textChanged, m_searchDelay, qOverload<>(&QTimer::start));
    connect(m_search, &QLineEdit::returnPressed, this, [this] { m_searchDelay->stop(); search(); });
    // DS2: what the list holds on the left, how many on the right.
    m_resultNote = label({}, "hubMeta", m_discover);
    m_resultNote->setObjectName("datasetResultNote");
    m_resultNote->setWordWrap(false);
    m_resultCount = label({}, "hubMeta", m_discover);
    m_resultCount->setObjectName("datasetResultCount");
    m_resultCount->setWordWrap(false);
    m_resultCount->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    {
        auto *summary = new QHBoxLayout;
        summary->setContentsMargins(24, 0, 24, 0);
        summary->setSpacing(12);
        summary->addWidget(m_resultNote, 1);
        summary->addWidget(m_resultCount);
        discover->addLayout(summary);
    }
    discover->addSpacing(8);
    m_status = label({}, "statusLabel", m_discover);
    m_status->hide();
    discover->addWidget(m_status);
    m_listHeader = new QWidget(m_discover);
    m_listHeader->setObjectName("datasetListHeader");
    discover->addWidget(m_listHeader);
    m_listRule = UiKit::hairline(Qt::Horizontal, m_discover);
    discover->addWidget(m_listRule);
    m_rowHost = new QWidget(m_discover);
    m_rows = new QVBoxLayout(m_rowHost);
    m_rows->setContentsMargins(0, 0, 0, 0);
    m_rows->setSpacing(0);
    discover->addWidget(m_rowHost);
    discover->addSpacing(14);
    m_loadMore = new Button("Load more datasets", m_discover);
    m_loadMore->setObjectName("hubLoadMore");
    m_loadMore->setAccessibleName("Load more datasets");
    m_loadMore->hide();
    connect(m_loadMore, &QPushButton::clicked, this, [this] { search(true); });
    discover->addWidget(m_loadMore, 0, Qt::AlignHCenter);
    layout->addWidget(m_discover);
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
    setTone(m_status, state);
    m_status->setVisible(!message.isEmpty());
}

void DatasetHubView::search(bool append) {
    if (!m_client || !m_client->isReady()) { status("Connect to the backend to search datasets.", "warn"); return; }
    if (!append) m_query = m_search->text().trimmed();
    m_searchDelay->stop();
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
    QLabel headProbe;   // the column heads' font, as the app style sheet sets it (no parent: the header rebuild deletes its children)
    UiKit::makeEyebrow(&headProbe);
    const DatasetColumns columns = datasetColumns(fontMetrics(), headProbe.fontMetrics());
    if (from == 0) {
        clear(m_rows);
        delete m_listHeader->layout();
        qDeleteAll(m_listHeader->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly));
        auto *head = new QHBoxLayout(m_listHeader);
        head->setContentsMargins(24, 4, 24, 8);
        head->setSpacing(10);
        auto *name = label("Dataset", "hubColumnHead", m_listHeader);
        UiKit::makeEyebrow(name);
        name->setWordWrap(false);
        head->addWidget(name, 1);
        for (const auto &[text, width] : QList<QPair<QString, int>>{{"Shape", columns.shape}, {"Rows", columns.rows}, {"Size", columns.size},
                 {"License", columns.license}, {"Downloads", columns.downloads}, {"Status", columns.status}})
            if (auto *columnHead = cell(text, width, m_listHeader, "hubColumnHead")) {
                UiKit::makeEyebrow(columnHead);
                if (text == "Status") columnHead->setAlignment(Qt::AlignRight | Qt::AlignVCenter);   // over the right-aligned badges
                head->addWidget(columnHead);
            }
    }
    const int count = m_results.size();
    if (!m_searching) {
        m_resultNote->setText(count == 0 ? (m_query.isEmpty() ? QStringLiteral("No datasets found.") : "No datasets match “" + m_query + "”. Try other words, or an exact org/name.")
                              : m_query.isEmpty() ? QStringLiteral("Popular for fine-tuning; web-scale pre-training corpora are left out until you search")
                                                  : "“" + m_query + "”");
        m_resultCount->setText(count == 0 ? QString() : countOf(count, "dataset") + (m_hasMore ? QStringLiteral(" shown") : QString()));
    }
    m_listHeader->setVisible(count > 0);
    m_listRule->setVisible(count > 0);
    for (int index = from; index < count; ++index) {
        const auto item = m_results[index].toObject();
        const auto repo = item.value("repo").toString();
        auto *row = new DatasetRow([this, repo] { openDetails(repo); }, m_rowHost);
        row->setProperty("repo", repo);
        row->setProperty("selected", repo == m_selectedRepo);
        row->setAccessibleName(repo);
        UiKit::setRowDivider(row);
        auto *line = new QHBoxLayout(row);
        line->setContentsMargins(24, 10, 24, 10);
        line->setSpacing(10);
        auto *identity = new QVBoxLayout;
        identity->setSpacing(3);
        auto *top = new QHBoxLayout;
        top->setSpacing(8);
        auto *name = new HubElideLabel("hubModelName", row);
        name->setFullText(title(item));
        name->setFitTip(repo);
        name->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);   // whole when it fits; a tag follows it
        top->addWidget(name, 0);
        if (item.value("gated").toBool()) {
            auto *gated = pill("Needs access", row);
            gated->setToolTip("The publisher asks you to request access on Hugging Face first");
            top->addWidget(gated, 0, Qt::AlignVCenter);
        }
        top->addStretch(1);
        identity->addLayout(top);
        QStringList facts{item.value("author").toString(repo.section('/', 0, 0))};
        const auto topics = labels(item.value("tasks"));
        if (!topics.isEmpty()) facts << topics.first();
        auto *meta = new HubElideLabel("hubRowMeta", row);
        meta->setFullText(facts.join(" · "));
        identity->addWidget(meta);
        const auto summary = item.value("summary").toString();
        if (!summary.isEmpty()) row->setToolTip(clip(summary, 400));
        line->addLayout(identity, 1);
        const QString shape = formatName(item.value("format").toString());
        line->addWidget(cell(shape.isEmpty() ? QStringLiteral("—") : shape, columns.shape, row));
        const double rows = item.value("row_count").toDouble();
        const QString rowText = rows > 0 ? rowsText(rows) : rowRange(item.value("size_category").toString());
        auto *rowCell = cell(rowText == "Not reported" ? QStringLiteral("—") : rowText, columns.rows, row);
        if (rows > 0) rowCell->setToolTip(QLocale().toString(qint64(rows)) + (item.value("row_count_split").toString() == "train" ? " rows in train" : " rows"));
        line->addWidget(rowCell);
        const double bytes = item.value("download_bytes").toDouble();
        line->addWidget(cell(bytes > 0 ? sizeText(bytes) : QStringLiteral("—"), columns.size, row));
        const auto license = item.value("license").toString();
        auto *licenseCell = cell(licenseName(license).isEmpty() ? QStringLiteral("—") : licenseName(license), columns.license, row, "hubLicense");
        licenseCell->setProperty("state", license.isEmpty() ? "" : commercialUse(license) ? "ok" : "warn");
        licenseCell->setToolTip(licenseUse(license));
        line->addWidget(licenseCell);
        line->addWidget(cell(countLabel(item.value("downloads").toDouble()), columns.downloads, row));
        const QString status = downloaded(repo) ? QStringLiteral("In library") : readiness(item.value("format").toString());
        // DS1: the status is an outlined badge at the right: In library green, Ready to train neutral, Needs columns amber.
        auto *statusCell = new QWidget(row);
        statusCell->setFixedWidth(columns.status);
        auto *statusLayout = new QHBoxLayout(statusCell);
        statusLayout->setContentsMargins(0, 0, 0, 0);
        statusLayout->addStretch(1);
        if (status == QStringLiteral("—") || status.isEmpty()) {
            auto *dash = label(QStringLiteral("—"), "hubRowValue", statusCell);
            dash->setWordWrap(false);
            dash->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
            statusLayout->addWidget(dash);
        } else {
            auto *badge = UiKit::badge(status, status == "In library" ? "ok" : status == "Needs columns" ? "warn" : "muted", statusCell);
            badge->setProperty("datasetStatus", true);
            statusLayout->addWidget(badge);
        }
        line->addWidget(statusCell);
        m_rows->addWidget(row);
        row->show();
    }
    m_loadMore->setVisible(m_hasMore && count > 0);
}

void DatasetHubView::openDetails(const QString &repo, const QString &returnTo) {
    if (repo.isEmpty()) return;
    m_returnTo = returnTo;
    if (!showingDetails()) m_selectedRepo = repo;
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
    m_page = nullptr;
    emit pageChanged();
    for (auto *row : m_rowHost->findChildren<QFrame *>("datasetHubRow")) {
        const bool selected = row->property("repo").toString() == m_selectedRepo;
        row->setProperty("selected", selected);
        row->style()->unpolish(row);
        row->style()->polish(row);
        if (selected) row->setFocus(Qt::OtherFocusReason);
    }
    if (!std::exchange(m_returnTo, QString()).isEmpty()) emit returnRequested();
}

void DatasetHubView::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    updateColumns();
}

void DatasetHubView::updateColumns() {
    if (!m_detailColumns || !m_rail) return;
    const bool narrow = width() < NarrowPage;
    m_detailColumns->setDirection(narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    m_rail->setMinimumWidth(292);
    m_rail->setMaximumWidth(narrow ? QWIDGETSIZE_MAX : 380);
    m_rail->setSizePolicy(narrow ? QSizePolicy::Preferred : QSizePolicy::Fixed, QSizePolicy::Preferred);
    if (m_railResizer) m_railResizer->setActive(!narrow);   // a dragged width holds while it sits beside the page
}

void DatasetHubView::renderDetails() {
    const int previousTab = m_tabs ? m_tabs->currentIndex() : 0;
    clear(m_detailLayout);
    m_tabs = nullptr;
    m_rail = nullptr;
    m_detailColumns = nullptr;
    m_page = nullptr;
    const auto &data = m_detail;
    const auto repo = m_detailRepo;
    m_page = new HubDetailPage(m_returnTo.isEmpty() ? QStringLiteral("Results") : m_returnTo, m_details);
    connect(m_page->backButton(), &QPushButton::clicked, this, &DatasetHubView::backToList);
    m_detailLayout->addWidget(m_page);

    // Until the page's data arrives there is nothing worth showing but that it is coming.
    if (m_detailLoading || !m_detailError.isEmpty()) {
        delete m_page->tabs();   // nothing is known yet: no tabs, no name, only the note
        m_page->clearTabs();
        m_page->band()->addSpacing(80);
        auto *note = label(m_detailLoading ? QStringLiteral("Loading…") : m_detailError, "hubMeta", m_page);
        note->setObjectName("datasetDetailNote");
        note->setAlignment(Qt::AlignHCenter);
        m_page->band()->addWidget(note);
        if (!m_detailError.isEmpty()) {
            auto *retry = new Button("Try again", m_page);
            connect(retry, &QPushButton::clicked, this, [this, repo] { openDetails(repo, m_returnTo); });
            m_page->band()->addWidget(retry, 0, Qt::AlignHCenter);
        }
        delete m_page->findChild<QLabel *>("hubDetailTitle");
        return;
    }

    const auto format = data.value("format").toString();
    const auto license = data.value("license").toString();
    const auto splits = data.value("splits").toArray();
    const auto viewerError = data.value("viewer_error").toString();
    const auto previewSplit = data.value("preview_split").toObject();
    const QString splitName = previewSplit.isEmpty() ? QString()
        : (previewSplit.value("config").toString() == "default" ? QString() : previewSplit.value("config").toString() + " / ") + previewSplit.value("split").toString();

    // ---- Heading: Hugging Face and Download for training; the name, In library, one line of facts.
    auto *page = new Button("Hugging Face", m_page);
    page->setObjectName("datasetDetailPage");
    page->setProperty("themeIcon", "external-link");
    page->setIcon(Theme::coloredIcon("external-link", QColor(Theme::textSecondary()), 14));
    page->setAccessibleName("Open " + repo + " on Hugging Face");
    connect(page, &QPushButton::clicked, this, [repo] { QDesktopServices::openUrl(QUrl("https://huggingface.co/datasets/" + repo)); });
    m_page->addAction(page);
    auto *download = new Button("Download for training", m_page);
    download->setObjectName("datasetDetailDownload");
    download->setProperty("primary", true);
    download->setProperty("themeIcon", "download");
    download->setProperty("themeIconTone", "onAccent");
    download->setIcon(Theme::coloredIcon("download", QColor(Theme::accentText()), 14));
    connect(download, &QPushButton::clicked, this, [this, repo] { openDownload(repo); });
    m_page->addAction(download);
    m_page->setTitle(title(data), repo);
    if (auto *heading = m_page->findChild<QLabel *>("hubDetailTitle")) heading->setAccessibleName("Dataset " + repo);
    if (downloaded(repo)) {
        auto *local = UiKit::tag("In library", "ok", m_page);
        local->setObjectName("hubLocalPill");
        m_page->addBadge(local);
    }
    if (data.value("gated").toBool()) m_page->addBadge(pill("Needs access", m_page));
    QStringList facts{data.value("author").toString(repo.section('/', 0, 0))};
    if (const auto topics = labels(data.value("tasks")); !topics.isEmpty()) facts << topics.first();
    if (!licenseName(license).isEmpty()) facts << licenseName(license);
    if (title(data) != repo.section('/', 1)) facts << repo;
    m_page->setMeta(facts.join(" · "));
    // The card's own links, as one small line of text links under the title.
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
        auto *linkRow = new QLabel(anchors.join(QString("&nbsp;&nbsp;·&nbsp;&nbsp;")), m_page);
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
        m_page->band()->addWidget(linkRow);
    }

    m_tabs = m_page->tabs();
    auto tab = [this](const QString &name) { return m_page->addTab(name); };
    auto paragraph = [](const QString &text, QWidget *parent) {
        auto *widget = label(text, "datasetProse", parent);
        widget->setTextInteractionFlags(Qt::TextSelectableByMouse);
        return widget;
    };

    // ---- Overview: the card's own words and how rows become training examples on the left;
    // the facts a training run depends on at a glance on the right.
    auto *overview = tab("Overview");
    m_detailColumns = new QBoxLayout(QBoxLayout::LeftToRight);
    m_detailColumns->setSpacing(24);
    auto *main = new QVBoxLayout;
    main->setSpacing(18);
    auto *about = surface(m_page, "About this dataset");
    const auto aboutText = data.value("about").toArray();
    if (aboutText.isEmpty())
        about->addWidget(label("The publisher has not described this dataset. The first rows and the columns show what it holds.", "hubMeta", about->parentWidget()));
    for (const auto &text : aboutText) about->addWidget(paragraph(text.toString(), about->parentWidget()));
    main->addWidget(about->parentWidget());
    const auto fit = trainingFit(data);
    auto *training = surface(m_page, "How the first rows become training examples");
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
    main->addWidget(training->parentWidget());
    for (const auto &value : data.value("sections").toArray()) {
        const auto section = value.toObject();
        auto *body = surface(m_page, topicTitle(section.value("topic").toString()));
        body->parentWidget()->setProperty("datasetTopic", section.value("topic").toString());
        for (const auto &text : section.value("paragraphs").toArray()) body->addWidget(paragraph(text.toString(), body->parentWidget()));
        main->addWidget(body->parentWidget());
    }
    main->addStretch();
    m_detailColumns->addLayout(main, 1);

    m_rail = new QWidget(m_page);
    m_rail->setMinimumWidth(292);
    auto *rail = new QVBoxLayout(m_rail);
    rail->setContentsMargins(0, 0, 0, 0);
    rail->setSpacing(18);
    QSet<QString> configs;
    for (const auto &value : splits) configs.insert(value.toObject().value("config").toString());
    const double rows = data.value("row_count").toDouble();
    const double bytes = data.value("download_bytes").toDouble();
    const auto rowSplit = data.value("row_count_split").toString();
    QStringList splitNames;
    for (const auto &value : splits) splitNames << value.toObject().value("split").toString();
    splitNames.removeDuplicates();
    auto *glance = surface(m_rail, "At a glance");
    QStringList annotations;
    for (const auto &value : data.value("annotations").toArray())
        if (value.toString() != "no-annotation") annotations << tagLabel(value.toString());
    QStringList sources;
    for (const auto &value : data.value("sources").toArray()) sources << value.toString().section(':', -1);
    if (sources.isEmpty() && data.value("original").toBool()) sources << "Original data";
    const auto languages = languageNames(data.value("languages").toArray());
    for (const auto &entry : QList<QPair<QString, QString>>{
             {rowSplit.isEmpty() || rowSplit == "all" ? QStringLiteral("Rows") : "Rows in " + rowSplit,
              rows > 0 ? rowsText(rows) : rowRange(data.value("size_category").toString())},
             {"Download size", bytes > 0 ? sizeText(bytes) : QStringLiteral("Not reported")},
             {"Shape", formatName(format).isEmpty() ? QStringLiteral("Not reported") : formatName(format)},
             {"Each row", formatName(format).isEmpty() ? QStringLiteral("Not reported") : formatNote(format)},
             {"Splits", splitNames.isEmpty() ? QStringLiteral("Not reported") : configs.size() > 1 ? listText(splitNames, 3) + QString(" in %1 subsets").arg(configs.size()) : listText(splitNames, 3)},
             {"Language", languages.size() > 3 ? QString("%1 languages").arg(languages.size()) : listText(languages, 3)},
             {"License", licenseName(license).isEmpty() ? QStringLiteral("Not reported") : licenseName(license)},
             {"Use", license.isEmpty() ? QStringLiteral("Not reported") : licenseUse(license)},
             {"Tasks", listText(labels(data.value("tasks")), 2)},
             {"Annotated by", listText(annotations, 2)},
             {"Built from", listText(sources, 2)},
             {"Files", data.value("file_count").toInt() > 0 ? QLocale().toString(data.value("file_count").toInt()) : QStringLiteral("Not reported")},
             {"Repository size", sizeText(data.value("storage_bytes").toDouble())},
             {"Updated", dateText(data.value("last_modified").toString())},
             {"Downloads", countLabel(data.value("downloads").toDouble()) + " / month"},
             {"Likes", countLabel(data.value("likes").toDouble())}}) {
        if (entry.second == "Not reported") continue;   // only what the publisher reports
        addSpec(glance, entry.first, entry.second);
    }
    rail->addWidget(glance->parentWidget());
    rail->addStretch();
    m_detailColumns->addWidget(m_rail, 0, Qt::AlignTop);
    m_railResizer = new PanelResizer(m_rail, Qt::LeftEdge, "datasetDetail", {0, 292, 520, 420});
    m_railResizer->onChanged([this](int) { if (m_railResizer && !m_railResizer->chosen()) updateColumns(); });
    overview->addLayout(m_detailColumns);
    overview->addStretch();

    const auto examples = data.value("examples").toArray();
    // Splits and columns: tables sized to their rows, so the page scrolls them.
    auto *structure = tab("Splits and columns");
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

    // First rows: each row as a record, a chat as its turns, so long text and conversations read
    // in full instead of being squeezed into table cells.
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
        // Hub downloads are marked on the rows and the dataset page ("hf:<org>/<name>/<subset>/<split>").
        QSet<QString> repos;
        for (const auto &value : doc.array()) {
            const auto source = value.toObject().value("source").toString();
            if (const auto repo = DatasetDownloads::hubRepo(source); !repo.isEmpty()) repos.insert(repo.toLower());
        }
        if (repos == self->m_localRepos) return;
        self->m_localRepos = repos;
        self->renderResults();
        if (self->showingDetails() && !self->m_detailLoading) self->renderDetails();
    });
}
