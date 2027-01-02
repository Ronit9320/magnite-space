#include "widgets/panelresizer.h"
#include "widgets/uikit.h"
#include "widgets/confirmation.h"
#include "panels/modelhubpanel.h"
#include "modelfacts.h"

#include "backend_client.h"
#include "download_manager.h"
#include "panels/adapterdialogs.h"
#include "panels/adapterstab.h"
#include "panels/datasethubview.h"
#include "panels/hubdetailpage.h"
#include "panels/hubui.h"
#include <QButtonGroup>
#include "panels/modelcard.h"
#include "theme.h"
#include "widgets/button.h"
#include "widgets/clicksurface.h"
#include "widgets/listrow.h"
#include "widgets/combobox.h"
#include "widgets/progressbar.h"
#include "widgets/surface.h"
#include "widgets/settingswindow.h"
#include "textformat.h"

#include <QSettings>
#include "widgets/tabwidget.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QKeyEvent>
#include <QScreen>
#include <QResizeEvent>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include "widgets/edgescrollbar.h"
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStyle>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace {
using namespace HubUi;

constexpr int pageSize = 30;

QString tokens(const QJsonValue &value) {
    const qint64 count = static_cast<qint64>(value.toDouble());
    if (count <= 0) return QStringLiteral("Not reported");
    return count % 1024 == 0 ? QString::number(count / 1024) + "K" : QLocale().toString(count);
}

QString bytes(const QJsonValue &value) {
    const auto size = static_cast<qint64>(value.toDouble());
    return value.isDouble() && size >= 0 ? ModelCard::formatBytes(size) : QStringLiteral("Not reported");
}

QString repoId(const QJsonObject &model) {
    return model.value("repo_id").toString();
}

// The model an adapter repository is for; empty for a model.
QString adapterFor(const QJsonObject &model) {
    return model.value("adapter_for").toString();
}

QString localId(QString repo) {
    return "huggingface:" + repo.replace('/', "--");
}

QUrl publisherUrl(const QString &repo) {
    QUrl url("https://huggingface.co");
    url.setPath('/' + repo);
    return url;
}

void dialogHeading(QVBoxLayout *layout, const QString &title, QDialog *dialog) {
    auto *header = new QWidget(dialog);
    header->setProperty("windowDragRegion", true);
    auto *row = new QHBoxLayout(header);
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(label(title, "hubDialogTitle", header), 1);
    row->addWidget(Ui::dialogCloseButton(dialog, header));
    layout->addWidget(header);
}

// One human name per Hub task, shared by the cards, the details page and the Task filter.
QString taskLabel(const QString &tag) {
    static const QHash<QString, QString> names{
        {"text-generation", "Text generation"}, {"image-text-to-text", "Image and text to text"},
        {"feature-extraction", "Embeddings"}, {"sentence-similarity", "Sentence similarity"},
        {"automatic-speech-recognition", "Speech recognition"}, {"text-to-speech", "Text to speech"},
        {"text-to-image", "Text to image"}, {"image-to-text", "Image to text"}, {"text-ranking", "Reranking"}};
    if (tag.isEmpty() || names.contains(tag)) return names.value(tag);
    QString name = tag;
    name.replace('-', ' ');
    name[0] = name[0].toUpper();
    return name;
}

// Empty when the publisher reports no task: nothing is shown rather than a made-up category.
QString taskName(const QJsonObject &model) {
    return taskLabel(model.value("pipeline_tag").toString());
}

constexpr auto defaultHubTask = "text-generation";   // the hub opens on models the app can chat with

QString description(const QJsonObject &model) {
    const QString task = model.value("pipeline_tag").toString();
    if (task == "text-generation") return "Text generation for assistants, writing and language workflows.";
    if (task == "feature-extraction" || task == "sentence-similarity") return "Text representations for semantic search, retrieval and similarity.";
    if (task == "image-text-to-text") return "Visual and text inputs for multimodal language workflows.";
    if (task == "text-to-image") return "Image generation from text prompts with a compatible engine.";
    if (task == "automatic-speech-recognition") return "Speech transcription with the publisher’s supported audio workflow.";
    return {};   // no task, no description: the card keeps the space but says nothing
}

Button *modelLink(const QString &repo, QWidget *parent) {
    auto *button = new Button(repo.section('/', 1), parent);
    button->setObjectName("hubModelName");
    button->setProperty("wordWrap", true);
    button->setProperty("leftAligned", true);
    button->setProperty("flushLabel", true);
    button->setProperty("hubRepo", repo);
    button->setFlat(true);
    button->setMinimumWidth(0);
    auto policy = QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    button->setSizePolicy(policy);
    button->setAccessibleName("Open model " + repo);
    button->setToolTip(repo);
    button->setAutoDefault(false);
    for (const int key : {int(Qt::Key_Return), int(Qt::Key_Enter)}) {
        auto *activate = new QShortcut(QKeySequence(key), button);
        activate->setContext(Qt::WidgetShortcut);
        QObject::connect(activate, &QShortcut::activated, button, &QPushButton::click);
    }
    return button;
}

class MemoryBreakdown : public QWidget {
public:
    explicit MemoryBreakdown(QWidget *parent) : QWidget(parent) {
        setFixedHeight(7);
        setAccessibleName("Estimated weight and cache memory");
    }
    void setValues(double weights, double cache, double capacity) {
        m_weights = weights;
        m_cache = cache;
        m_capacity = std::max(capacity, weights + cache);
        update();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(Theme::meterTrack()));
        painter.drawRoundedRect(rect(), 2, 2);
        if (m_capacity <= 0) return;
        const double weights = width() * m_weights / m_capacity;
        const double cache = width() * m_cache / m_capacity;
        painter.fillRect(QRectF(0, 0, weights, height()), QColor(Theme::accentPrimary()));
        painter.fillRect(QRectF(weights, 0, cache, height()), QColor(Theme::comparisonSeries()));
    }
private:
    double m_weights = 0;
    double m_cache = 0;
    double m_capacity = 0;
};

void clearLayout(QLayout *layout) {
    while (auto *item = layout->takeAt(0)) {
        if (auto *child = item->layout()) clearLayout(child);
        if (auto *widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
}

// A page body with the workspace's side margins (the list page draws its own full-width lines instead).
QWidget *padded(QWidget *body, QWidget *parent, int top = 16, int side = 24) {
    auto *box = new QWidget(parent);
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(side, top, side, 0);
    layout->setSpacing(0);
    layout->addWidget(body);
    return box;
}

QWidget *scrollPage(QWidget *body, QWidget *parent) {
    auto *scroll = new QScrollArea(parent);
    scroll->setObjectName("cardScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->viewport()->setAutoFillBackground(false);
    scroll->setWidget(body);
    EdgeScrollBar::attach(scroll);
    return scroll;
}

// Room for a utility dialog: the window it opens over (or the screen, if smaller), less a margin.
int dialogRoom(const QWidget *panel) {
    const QWidget *host = panel->window();
    return std::min(host->height(), host->screen()->availableGeometry().height()) - 60;
}
}

ModelHubPanel::ModelHubPanel(QWidget *parent)
    : BasePanel("Model hub", parent, true) {
    setObjectName("modelHubPanel");
    embedInWorkspace();   // edge to edge: the toolbar and list draw full-width divider lines (D1)
    contentLayout()->setSpacing(0);
    m_pages = new QStackedWidget(this);
    contentLayout()->addWidget(m_pages, 1);
    setupDiscovery();
    m_details = new QWidget(m_pages);
    m_detailLayout = new QVBoxLayout(m_details);
    m_detailLayout->setContentsMargins(0, 0, 0, 16);
    m_detailLayout->setSpacing(18);
    m_pages->addWidget(scrollPage(padded(m_details, m_pages, 0, 0), m_pages));   // the page draws its own insets
    m_datasetView = new DatasetHubView(m_pages);
    m_pages->addWidget(scrollPage(padded(m_datasetView, m_pages, 12, 0), m_pages));   // rows and dividers run edge to edge
    connect(m_datasetView, &DatasetHubView::datasetsChanged, this, &ModelHubPanel::datasetsChanged);
    connect(m_datasetView, &DatasetHubView::returnRequested, this, &ModelHubPanel::returnRequested);
    connect(m_datasetView, &DatasetHubView::pageChanged, this, [this] {
        // A dataset's page, like a model's, starts right under the Models header (MD1, DS3).
        const bool page = m_pages->currentIndex() == 1 || (m_pages->currentIndex() == 2 && m_datasetView->showingDetails());
        if (m_toolbar) { m_toolbar->setVisible(!page); m_toolbarRule->setVisible(!page); }
        if (auto *scroll = qobject_cast<QScrollArea *>(m_pages->widget(2))) scroll->verticalScrollBar()->setValue(0);
    });
    // One toolbar over both lists: Models | Datasets, then the model list's search, sort and Filters.
    auto *toolbarBox = new QWidget(this);
    toolbarBox->setObjectName("hubToolbar");
    auto *toolbar = new QHBoxLayout(toolbarBox);
    toolbar->setContentsMargins(24, 10, 24, 10);
    toolbar->setSpacing(10);
    m_kind = new QWidget(this);
    m_kind->setObjectName("hubKind");
    m_kind->setAttribute(Qt::WA_StyledBackground);
    auto *views = new QHBoxLayout(m_kind);
    views->setContentsMargins(2, 2, 2, 2);   // a filled group (D2)
    views->setSpacing(2);
    m_viewTabs = new QButtonGroup(this);
    for (const auto &name : {QString("Models"), QString("Datasets")}) {
        auto *tab = new QPushButton(name, m_kind);
        tab->setObjectName("hubViewTab");
        tab->setCheckable(true);
        tab->setFocusPolicy(Qt::TabFocus);   // a click switches the view without leaving a focus mark
        tab->setAccessibleName("Show " + name.toLower());
        tab->setCursor(Qt::PointingHandCursor);
        m_viewTabs->addButton(tab, m_viewTabs->buttons().size());
        views->addWidget(tab);
    }
    m_viewTabs->button(0)->setChecked(true);
    m_kind->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    toolbar->addWidget(m_kind);
    toolbar->addWidget(m_modelTools, 1);
    toolbar->addStretch(0);   // takes the row when the model tools are hidden (a model's page, Datasets)
    const int pagesAt = contentLayout()->indexOf(m_pages);
    contentLayout()->insertWidget(pagesAt, toolbarBox);
    m_toolbar = toolbarBox;
    m_toolbarRule = UiKit::hairline(Qt::Horizontal, this);
    contentLayout()->insertWidget(pagesAt + 1, m_toolbarRule);
    connect(m_viewTabs, &QButtonGroup::idClicked, this, [this](int id) { if (id == 1) showDatasets(); else showModels(); });
    // Opening a model page from elsewhere (Library, search) is the Models view again.
    connect(m_pages, &QStackedWidget::currentChanged, this, [this](int index) {
        if (auto *tab = m_viewTabs->button(index == 2 ? 1 : 0)) tab->setChecked(true);
        if (index != 2) m_modelsPage = index;
        m_modelTools->setVisible(index == 0);
        // MD1: a model's page has no Models | Datasets switch or search; its header starts under the Models header.
        const bool page = index == 1 || (index == 2 && m_datasetView->showingDetails());
        m_toolbar->setVisible(!page);
        m_toolbarRule->setVisible(!page);
        m_status->setVisible(index != 2 && !m_status->text().isEmpty());
    });
    m_downloadStrip = new QFrame(this);
    m_downloadStrip->setObjectName("hubDownloadStrip");
    auto *download = new QHBoxLayout(m_downloadStrip);
    download->setContentsMargins(14, 10, 14, 10);
    m_downloadText = label({}, "hubMeta", m_downloadStrip);
    m_progress = new ProgressBar(m_downloadStrip);
    m_progress->setRange(0, 100);
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(5);
    m_cancelButton = new Button("Cancel download", m_downloadStrip);
    m_cancelButton->setObjectName("hubCancelDownload");
    m_viewDownloads = new Button("All downloads", m_downloadStrip);
    m_viewDownloads->setAccessibleName("Open the Downloads workspace");
    connect(m_viewDownloads, &QPushButton::clicked, this, &ModelHubPanel::downloadsRequested);
    download->addWidget(m_downloadText, 2);
    download->addWidget(m_progress, 1);
    download->addWidget(m_viewDownloads);
    download->addWidget(m_cancelButton);
    contentLayout()->addWidget(m_downloadStrip);
    m_downloadStrip->hide();
    m_status = label("Connect to the backend to discover models.", "statusLabel", this);
    m_status->setProperty("hubFooter", true);   // a divider separates it from the scrolling cards
    m_status->setContentsMargins(24, 0, 24, 0);
    contentLayout()->addWidget(m_status);
    connect(m_cancelButton, &QPushButton::clicked, this, &ModelHubPanel::cancelDownload);
    setDownloadManager(new DownloadManager(this));
    auto *find = new QShortcut(QKeySequence::Find, this);
    find->setContext(Qt::WidgetWithChildrenShortcut);
    connect(find, &QShortcut::activated, this, [this] { backToDiscovery(); m_search->setFocus(); m_search->selectAll(); });
    auto *back = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Left), this);
    back->setContext(Qt::WidgetWithChildrenShortcut);
    connect(back, &QShortcut::activated, this, &ModelHubPanel::goBack);
}

void ModelHubPanel::setupDiscovery() {
    // The toolbar half: search as you type, sort, Filters with a count of what is set.
    m_modelTools = new QWidget(this);
    auto *tools = new QHBoxLayout(m_modelTools);
    tools->setContentsMargins(0, 0, 0, 0);
    tools->setSpacing(8);
    m_search = new QLineEdit(m_modelTools);
    m_search->setObjectName("hubSearch");
    m_search->setAccessibleName("Search Hub models");
    m_search->setPlaceholderText("Search Hugging Face models: qwen, llama, coder…");
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Theme::coloredIcon("search", QColor(Theme::textMuted()), 16), QLineEdit::LeadingPosition);
    m_searchDelay = new QTimer(this);
    m_searchDelay->setSingleShot(true);
    m_searchDelay->setInterval(300);
    connect(m_searchDelay, &QTimer::timeout, this, [this] { this->search(); });
    connect(m_search, &QLineEdit::textChanged, m_searchDelay, qOverload<>(&QTimer::start));
    connect(m_search, &QLineEdit::returnPressed, this, [this] { m_searchDelay->stop(); this->search(); });
    m_sort = new ComboBox(m_modelTools);
    m_sort->setObjectName("hubSort");
    m_sort->setAccessibleName("Sort models");
    m_sort->addItems({"Most downloaded", "Most liked", "Smallest repository", "Name A–Z"});
    m_filterButton = new Button("Filters", m_modelTools);
    m_filterButton->setObjectName("hubFilters");
    m_filterButton->setAccessibleName("Filter models");
    m_filterButton->setIcon(Theme::coloredIcon("list-filter", QColor(Theme::textSecondary()), 14));
    m_filterButton->setProperty("themeIcon", "list-filter");
    auto *filterBox = new QWidget(m_modelTools);
    auto *filterRow = new QHBoxLayout(filterBox);
    filterRow->setContentsMargins(0, 0, 0, 0);
    filterRow->setSpacing(0);
    filterRow->addWidget(m_filterButton);
    m_filterBadge = new QLabel(filterBox);
    m_filterBadge->setObjectName("hubFiltersBadge");
    m_filterBadge->setAlignment(Qt::AlignCenter);
    m_filterBadge->hide();
    filterRow->addSpacing(4);
    filterRow->addWidget(m_filterBadge, 0, Qt::AlignVCenter);
    tools->addWidget(m_search, 1);
    tools->addWidget(m_sort);
    tools->addWidget(filterBox);
    connect(m_filterButton, &QPushButton::clicked, this, &ModelHubPanel::openFilters);
    m_filters.task = QSettings().value("hub/task", defaultHubTask).toString();

    // The list page: what the list holds and this computer's memory, the column heads, the rows.
    m_discovery = new QWidget(m_pages);
    auto *layout = new QVBoxLayout(m_discovery);
    layout->setContentsMargins(0, 0, 0, 24);   // D9: room under the last row
    layout->setSpacing(0);
    auto *summary = new QHBoxLayout;
    summary->setContentsMargins(24, 10, 24, 6);
    summary->setSpacing(12);
    m_activeFilters = label({}, "hubMeta", m_discovery);
    m_activeFilters->setObjectName("hubActiveFilters");
    m_activeFilters->setWordWrap(false);
    summary->addWidget(m_activeFilters, 1);
    m_resultCount = label("Discover models from Hugging Face", "hubMeta", m_discovery);
    m_resultCount->setAccessibleName("Result count");
    m_resultCount->setWordWrap(false);
    m_resultCount->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    summary->addWidget(m_resultCount);
    m_deviceStrip = new QWidget(m_discovery);
    m_deviceStrip->setObjectName("hubDeviceStrip");
    auto *device = new QHBoxLayout(m_deviceStrip);
    device->setContentsMargins(0, 0, 0, 0);
    device->setSpacing(8);
    auto *deviceIcon = label({}, "hubDeviceIcon", m_deviceStrip);
    deviceIcon->setProperty("themeIcon", "cpu");
    deviceIcon->setProperty("themeIconSize", 14);
    deviceIcon->setPixmap(Theme::coloredIcon("cpu", QColor(Theme::textSecondary()), 14).pixmap(14, 14));
    deviceIcon->setFixedSize(15, 15);
    deviceIcon->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    device->addWidget(deviceIcon);
    m_device = label("Reading your hardware…", "hubDeviceName", m_deviceStrip);
    device->addWidget(m_device);
    m_deviceMeta = label({}, "hubMeta", m_deviceStrip);
    device->addWidget(m_deviceMeta);
    m_deviceUsage = new ProgressBar(m_deviceStrip);
    m_deviceUsage->setObjectName("hubDeviceUsage");
    m_deviceUsage->setAccessibleName("Device memory in use");
    m_deviceUsage->setRange(0, 100);
    m_deviceUsage->setTextVisible(false);
    m_deviceUsage->setFixedSize(56, 4);
    m_deviceUsage->setProperty("raisedTrack", true);   // on the bare canvas the inset track would vanish
    m_deviceUsage->hide();
    device->addWidget(m_deviceUsage);
    m_deviceFree = label({}, "hubMeta", m_deviceStrip);
    m_deviceFree->setObjectName("hubDeviceFree");
    device->addWidget(m_deviceFree);
    m_deviceButton = new Button("Details", m_deviceStrip);
    m_deviceButton->setObjectName("hubDeviceDetails");
    m_deviceButton->setFlat(true);
    m_deviceButton->setProperty("quietFocus", true);
    m_deviceButton->setAccessibleName("Device details");
    m_deviceButton->setToolTip("Every reading for this computer");
    connect(m_deviceButton, &QPushButton::clicked, this, &ModelHubPanel::showDeviceDetails);
    device->addWidget(m_deviceButton);
    for (auto *text : {m_device, m_deviceMeta, m_deviceFree}) {
        text->setWordWrap(false);
        text->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    }
    // D3: the summary is the active filters and the count only. The hardware reading stays (the Filters
    // dialog and the fit verdicts use it) but is not shown on this line.
    m_deviceStrip->hide();
    layout->addLayout(summary);

    m_listHeader = new QWidget(m_discovery);
    m_listHeader->setObjectName("hubListHeader");
    layout->addWidget(m_listHeader);
    m_listRule = UiKit::hairline(Qt::Horizontal, m_discovery);
    layout->addWidget(m_listRule);
    m_rowHost = new QWidget(m_discovery);
    m_rows = new QVBoxLayout(m_rowHost);
    m_rows->setContentsMargins(0, 0, 0, 0);
    m_rows->setSpacing(0);
    layout->addWidget(m_rowHost);
    m_empty = new EmptyState("search", "Find a model", "Search a model family, or refresh to browse the most downloaded models.", m_discovery);
    m_empty->setMinimumHeight(160);
    layout->addWidget(m_empty);
    layout->addSpacing(14);
    m_loadMore = new Button("Load more models", m_discovery);
    m_loadMore->setObjectName("hubLoadMore");
    layout->addWidget(m_loadMore, 0, Qt::AlignHCenter);
    m_loadMore->hide();
    m_compareTray = new QFrame(m_discovery);
    m_compareTray->setObjectName("hubCompareTray");
    auto *compare = new QHBoxLayout(m_compareTray);
    compare->setContentsMargins(24, 10, 24, 10);   // MD9: kept, as a full-width strip with a divider above
    m_compareCount = label({}, "hubMeta", m_compareTray);
    m_compareButton = new Button("Compare models", m_compareTray);
    m_compareButton->setObjectName("hubCompareModels");
    auto *clear = new Button("Clear comparison", m_compareTray);
    clear->setObjectName("hubClearComparison");
    compare->addWidget(m_compareCount, 1);
    compare->addWidget(m_compareButton);
    compare->addWidget(clear);
    contentLayout()->addWidget(m_compareTray);
    m_compareTray->hide();
    layout->addStretch();
    m_pages->addWidget(scrollPage(m_discovery, m_pages));

    connect(m_loadMore, &QPushButton::clicked, this, [this] { this->search(true); });
    connect(m_sort, &QComboBox::currentIndexChanged, this, &ModelHubPanel::renderCards);
    connect(m_compareButton, &QPushButton::clicked, this, &ModelHubPanel::showComparison);
    connect(clear, &QPushButton::clicked, this, [this] { m_compared.clear(); m_comparisonData.clear(); status({}); renderCards();
        if (m_pages->currentIndex() == 1) renderDetails(); });
}

void ModelHubPanel::request(const QString &path, Reply reply) {
    if (!m_client || !m_client->isReady()) return;
    QPointer<ModelHubPanel> guard(this);
    m_client->get(path, [guard, reply = std::move(reply)](int code, const QJsonDocument &document) {
        if (guard) reply(code, document);
    });
}

void ModelHubPanel::setDatasetDownloads(DatasetDownloads *downloads) { m_datasetView->setDatasetDownloads(downloads); }

void ModelHubPanel::showDatasets(const QString &repo) {
    m_pages->setCurrentIndex(2);
    m_datasetView->activate();
    if (!repo.isEmpty()) m_datasetView->openDownload(repo);
}

void ModelHubPanel::revealDatasetFrom(const QString &repo, const QString &returnTo) {
    showDatasets();
    m_datasetView->openDetails(repo, returnTo);
}

void ModelHubPanel::showModels() { m_pages->setCurrentIndex(m_modelsPage); }

void ModelHubPanel::setBackendClient(BackendClient *client) {
    m_client = client;
    if (m_downloads) m_downloads->setBackendClient(client);
    m_datasetView->setBackendClient(client);
    refreshDevice();
    search();
}

void ModelHubPanel::refresh() {
    refreshDevice();
    if (!m_searching) search();
}

void ModelHubPanel::showEvent(QShowEvent *event) {
    BasePanel::showEvent(event);
    refreshDevice();
    refreshLocalState();
    if (!m_loaded && !m_searching && m_client && m_client->isReady()) search();
    if (m_pages->currentIndex() == 2) m_datasetView->activate();
}

void ModelHubPanel::refreshLocalState() {
    if (m_models.isEmpty() && m_detailRepo.isEmpty()) return;
    if (!adapterFor(m_detailData).isEmpty())
        request("/adapters", [this, repo = m_detailRepo](int code, const QJsonDocument &document) {
            if (code != 200 || repo != m_detailRepo) return;
            const auto found = AdaptersTab::installed(document.array());
            const QString id = found.value(AdaptersTab::installedKey(repo));
            for (auto *data : {&m_detailData, &m_metadata[repo]}) {
                (*data)["downloaded"] = !id.isEmpty();
                (*data)["adapter_id"] = id;
                (*data)["adapter_files"] = AdaptersTab::markFiles(data->value("adapter_files").toArray(), repo, found);
            }
            updateDownloadUi();
        });
    request("/models?source=huggingface", [this](int code, const QJsonDocument &document) {
        if (code != 200 || !document.isArray()) return;
        QSet<QString> local;
        m_localModels.clear();
        for (const auto &entry : document.array()) {
            const auto model = entry.toObject();
            if (model.value("status").toString("ready") != "ready" || model.value("adapter_only").toBool()) continue;
            const QString ref = model.value("ref").toString().toLower();
            local.insert(ref);
            m_localModels.insert(ref, model);
        }
        for (auto &entry : m_models) entry["downloaded"] = local.contains(repoId(entry).toLower()) && !downloadingModel(repoId(entry));
        for (auto it = m_metadata.begin(); it != m_metadata.end(); ++it) if (adapterFor(it.value()).isEmpty()) it.value()["downloaded"] = local.contains(it.key().toLower()) && !downloadingModel(it.key());
        if (!m_detailRepo.isEmpty() && adapterFor(m_detailData).isEmpty()) m_detailData["downloaded"] = local.contains(m_detailRepo.toLower()) && !downloadingModel(m_detailRepo);
        updateDownloadUi();
        if (m_pages->currentIndex() == 0) renderCards();
    });
}

void ModelHubPanel::search(bool append) {
    if (!m_client || !m_client->isReady()) { status("Backend not connected."); return; }
    if (append && (m_searching || !m_hasMore)) return;
    const auto generation = ++m_searchGeneration;
    m_searching = true;
    m_loaded = true;
    if (!append) {
        m_searchDelay->stop();   // a search started now (Search, Enter, a filter) makes the pending type-ahead one redundant
        m_query = m_search->text().trimmed();
    }
    const int offset = append ? m_offset : 0;
    QUrlQuery query;
    query.addQueryItem("q", m_query);
    query.addQueryItem("limit", QString::number(pageSize));
    query.addQueryItem("offset", QString::number(offset));
    if (!m_filters.task.isEmpty()) query.addQueryItem("task", m_filters.task);
    m_searchDelay->stop();
    m_loadMore->setEnabled(false);
    if (m_models.isEmpty()) m_empty->hide();
    status("Searching Hugging Face…");
    request("/models/discover?" + query.toString(QUrl::FullyEncoded), [this, generation, append, offset](int code, const QJsonDocument &document) {
        if (generation != m_searchGeneration) return;
        m_searching = false;
        m_loadMore->setEnabled(true);
        if (code != 200 || !document.isArray()) {
            renderCards();
            status("Could not search the Hub. " + document.object().value("detail").toString(), "error");
            emit searchFinished(false);
            return;
        }
        if (!append) m_models.clear();
        for (const auto &value : document.array()) {
            const auto model = value.toObject();
            const auto repo = repoId(model);
            if (repo.isEmpty()) continue;
            auto existing = std::find_if(m_models.begin(), m_models.end(), [&repo](const QJsonObject &entry) { return repoId(entry) == repo; });
            if (existing == m_models.end()) m_models.append(model);
        }
        m_offset = offset + document.array().size();
        m_hasMore = document.array().size() == pageSize && m_offset <= 1000;
        renderCards();
        status(QString());   // the result count above the cards says what was found
        emit searchFinished(true);
        QUrlQuery sizes;
        for (const auto &value : document.array()) sizes.addQueryItem("repo", repoId(value.toObject()));
        if (document.array().isEmpty()) return;
        request("/models/sizes?" + sizes.toString(QUrl::FullyEncoded), [this](int sizeCode, const QJsonDocument &sizeDoc) {
            if (sizeCode != 200) return;
            const auto data = sizeDoc.object();
            for (auto &model : m_models) {
                if (data.contains(repoId(model))) model["total_bytes"] = data.value(repoId(model));
            }
            renderCards();
        });
    });
}

double ModelHubPanel::availableMemory() const {
    const double total = m_telemetry.value("total_bytes").toDouble();
    return total > 0 && m_telemetry.value("used_bytes").isDouble() ? std::max(0.0, total - m_telemetry.value("used_bytes").toDouble()) : 0;
}

void ModelHubPanel::openFilters() {
    QString hardware;
    if (!m_telemetry.isEmpty()) {
        QStringList parts{known(m_telemetry.value("device").toString())};
        if (m_telemetry.value("total_bytes").toDouble() > 0)
        {   // One plain word for the memory: "VRAM", "unified" (Apple's Unified/system RAM), "RAM", or "memory".
            const QString kind = m_telemetry.value("kind").toString();
            const QString word = kind == "VRAM" ? QStringLiteral(" VRAM") : kind.contains("unified", Qt::CaseInsensitive) ? QStringLiteral(" unified")
                               : kind.contains("RAM", Qt::CaseInsensitive) ? QStringLiteral(" RAM") : QStringLiteral(" memory");
            parts << bytes(m_telemetry.value("total_bytes")) + word;
        }
        if (availableMemory() > 0) parts << ModelCard::formatBytes(static_cast<qint64>(availableMemory())) + " free now";
        hardware = parts.join(" · ");
    }
    const double available = availableMemory();
    HubFilterDialog dialog(m_filters, defaultHubTask, hardware, [this, available](const HubFilters &filters) {
        return int(std::count_if(m_models.cbegin(), m_models.cend(), [&](const QJsonObject &model) { return filters.keeps(model, available); }));
    }, this);
    connect(&dialog, &HubFilterDialog::deviceDetailsRequested, this, &ModelHubPanel::showDeviceDetails);
    dialog.adjustSize();
    if (dialog.exec() == QDialog::Accepted) applyFilters(dialog.filters());
}

void ModelHubPanel::applyFilters(const HubFilters &filters) {
    const bool newTask = filters.task != m_filters.task;
    m_filters = filters;
    QSettings().setValue("hub/task", m_filters.task);
    if (newTask) search();   // the Hub filters by task, so the count and paging follow it
    renderCards();
}

namespace {
// "7B", "3.2B", "135M": a row's parameter count.
QString paramsText(double parameters) {
    if (!(parameters > 0)) return QStringLiteral("—");
    if (parameters < 1e9) return QString::number(qRound(parameters / 1e6)) + "M";
    QString text = QString::number(parameters / 1e9, 'f', 1);
    if (text.endsWith(".0")) text.chop(2);
    return text + "B";
}

QString formatsText(const QJsonObject &model) {
    const auto formats = model.value("formats").toArray();
    const bool gguf = formats.contains("gguf"), safetensors = formats.contains("safetensors");
    if (gguf && safetensors) return QStringLiteral("GGUF, ST");
    if (gguf) return QStringLiteral("GGUF");
    if (safetensors) return QStringLiteral("Safetensors");
    return formats.isEmpty() ? QStringLiteral("—") : formats.first().toString();
}

// A row's verdict on this computer, from the parameter estimate (the model's page has the exact one).
QString fitWord(ModelFacts::Fit fit) {
    switch (fit) {
        case ModelFacts::Fit::Fits: return QStringLiteral("Fits");
        case ModelFacts::Fit::Tight: return QStringLiteral("Tight");
        case ModelFacts::Fit::TooLarge: return QStringLiteral("Too big");
        case ModelFacts::Fit::Unknown: break;
    }
    return QStringLiteral("—");
}

QString fitState(ModelFacts::Fit fit) {
    return fit == ModelFacts::Fit::Fits ? "ok" : fit == ModelFacts::Fit::Tight ? "warn" : fit == ModelFacts::Fit::TooLarge ? "error" : "";
}

// Column widths follow the font, so the larger interface sizes keep every value whole.
struct Columns { int params, context, format, downloads, likes, updated, fit, compare; };
// Between the model name and the first number: a long name elides before it, never runs up against Params.
constexpr int kNameGutter = 28;
// Each column fits its widest value and its small-caps heading (head: the heading font, letter spacing included).
Columns columnsFor(const QFontMetrics &metrics, const QFontMetrics &head) {
    const auto room = [&](const QString &widest, const QString &heading) {
        return qMax(metrics.horizontalAdvance(widest) + 14, head.horizontalAdvance(heading.toUpper()) + 20);   // headings: letter spacing after the last capital too
    };
    return {room("Params", "Params"), room("Context", "Context"), room("GGUF, ST", "Format"), room("Downloads", "Downloads"),
            room("Likes", "Likes"), room("11mo ago", "Updated"), room("On this PC", "On this PC"), metrics.horizontalAdvance("Added ✓") + 24};
}

// How long ago the Hub last saw a change: "today", "5d ago", "2w ago", "3mo ago", "2y ago"; "—" when unknown.
QString agoText(const QDateTime &when) {
    if (!when.isValid()) return QStringLiteral("—");
    const qint64 days = qMax<qint64>(0, when.daysTo(QDateTime::currentDateTimeUtc()));
    if (days < 1) return QStringLiteral("today");
    if (days < 7) return QString("%1d ago").arg(days);
    if (days < 30) return QString("%1w ago").arg(days / 7);
    if (days < 365) return QString("%1mo ago").arg(days / 30);
    return QString("%1y ago").arg(days / 365);
}

QLabel *cell(const QString &text, int width, QWidget *parent, const QString &style = "hubRowValue") {
    auto *value = label(text, style, parent);
    value->setWordWrap(false);
    value->setFixedWidth(width);
    value->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    value->setProperty("unknown", text == "—");
    return value;
}
}

void ModelHubPanel::renderCards() {
    if (!m_rows || !m_sort) return;
    QString focusedRepo, focusedAction;
    if (auto *focus = QApplication::focusWidget(); focus && m_rowHost->isAncestorOf(focus)) {
        focusedRepo = focus->property("hubRepo").toString();
        focusedAction = focus->objectName();
    }
    clearLayout(m_rows);
    QLabel headProbe;   // the column heads' font, as the app style sheet sets it (no parent: the header rebuild deletes its children)
    UiKit::makeEyebrow(&headProbe);
    const Columns columns = columnsFor(fontMetrics(), headProbe.fontMetrics());
    {   // Column heads, rebuilt with the rows so they follow the interface size.
        delete m_listHeader->layout();
        qDeleteAll(m_listHeader->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly));
        auto *head = new QHBoxLayout(m_listHeader);
        head->setContentsMargins(24, 4, 24, 8);
        head->setSpacing(10);
        auto *name = label("Model", "hubColumnHead", m_listHeader);
        UiKit::makeEyebrow(name);
        name->setWordWrap(false);
        head->addWidget(name, 1);
        head->addSpacing(kNameGutter);   // a spacer replaces the layout spacing on both sides
        for (const auto &[text, width] : QList<QPair<QString, int>>{{"Params", columns.params}, {"Context", columns.context},
                 {"Format", columns.format}, {"Downloads", columns.downloads}, {"Likes", columns.likes}, {"Updated", columns.updated}, {"On this PC", columns.fit}})
            if (auto *columnHead = cell(text, width, m_listHeader, "hubColumnHead")) {
                UiKit::makeEyebrow(columnHead);
                if (text == "On this PC") columnHead->setAlignment(Qt::AlignRight | Qt::AlignVCenter);   // over the right-aligned badges
                head->addWidget(columnHead);
            }
    }
    auto sorted = m_models;
    const int sort = m_sort->currentIndex();
    std::stable_sort(sorted.begin(), sorted.end(), [sort](const QJsonObject &left, const QJsonObject &right) {
        if (sort == 3) return repoId(left).compare(repoId(right), Qt::CaseInsensitive) < 0;
        if (sort == 2) {
            const double a = left.value("total_bytes").toDouble(-1), b = right.value("total_bytes").toDouble(-1);
            return a >= 0 && (b < 0 || a < b);
        }
        return left.value(sort == 1 ? "likes" : "downloads").toDouble() > right.value(sort == 1 ? "likes" : "downloads").toDouble();
    });
    const double available = availableMemory();
    int shown = 0;
    QWidget *refocus = nullptr;
    for (const auto &model : sorted) {
        if (!m_filters.keeps(model, available)) continue;
        ++shown;
        const auto repo = repoId(model);
        auto *row = new ListRow("hubModelRow", [this, repo] { openDetails(repo); }, m_rowHost);
        row->setProperty("repo", repo);
        row->setProperty("hubRepo", repo);
        row->setProperty("hubModel", model);
        row->setProperty("selected", repo == m_selectedRepo);
        row->setProperty("compared", m_compared.contains(repo));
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
        name->setFullText(repo.section('/', 1));
        name->setFitTip(repo);
        name->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);   // its whole width when there is room, eliding below that
        // D6: "In library" sits right after the name; the name still elides before it when long.
        top->addWidget(name, 0);
        if (model.value("downloaded").toBool()) {
            auto *local = UiKit::tag("In library", "ok", row);
            local->setObjectName("hubLocalPill");
            local->setToolTip("In library");
            top->addWidget(local, 0, Qt::AlignVCenter);
        }
        if (const QString base = adapterFor(model); !base.isEmpty()) {
            auto *adapter = UiKit::tag("Adapter for " + base.section('/', -1), "muted", row);
            adapter->setToolTip("Changes " + base + " and needs it to run");
            top->addWidget(adapter, 0, Qt::AlignVCenter);
        }
        top->addStretch(1);
        identity->addLayout(top);
        QStringList facts{repo.section('/', 0, 0)};
        if (!taskName(model).isEmpty()) facts << taskName(model);
        if (!model.value("license").toString().isEmpty()) facts << model.value("license").toString();
        auto *meta = new HubElideLabel("hubRowMeta", row);
        meta->setFullText(facts.join(" · "));
        identity->addWidget(meta);
        line->addLayout(identity, 1);
        line->addSpacing(kNameGutter);
        line->addWidget(cell(paramsText(model.value("parameters").toDouble()), columns.params, row));
        const QString context = tokens(model.value("context_length"));
        line->addWidget(cell(context == "Not reported" ? QStringLiteral("—") : context, columns.context, row));
        line->addWidget(cell(formatsText(model), columns.format, row));
        line->addWidget(cell(countLabel(model.value("downloads").toDouble()), columns.downloads, row));
        line->addWidget(cell(countLabel(model.value("likes").toDouble()), columns.likes, row));
        const auto changed = QDateTime::fromString(model.value("last_modified").toString(), Qt::ISODate);
        auto *updated = cell(agoText(changed), columns.updated, row);
        updated->setProperty("column", "updated");
        if (changed.isValid()) updated->setToolTip("Updated " + displayDate(changed));
        line->addWidget(updated);
        // D5: the verdict is an outlined badge at the right of its column. Compare lives on the model's page (D4).
        auto *fitCell = new QWidget(row);
        fitCell->setFixedWidth(columns.fit);
        auto *fitLayout = new QHBoxLayout(fitCell);
        fitLayout->setContentsMargins(0, 0, 0, 0);
        fitLayout->addStretch(1);
        auto *fit = UiKit::badge({}, "muted", fitCell);
        fit->setProperty("hubFit", true);   // keeps the badge's own object name, which its style needs
        fitLayout->addWidget(fit);
        line->addWidget(fitCell);
        m_rows->addWidget(row);
        row->show();
        if (focusedRepo == repo) refocus = row;
    }
    if (refocus) refocus->setFocus(Qt::OtherFocusReason);
    const int active = m_filters.activeCount(defaultHubTask);
    m_filterBadge->setText(QString::number(active));
    m_filterBadge->setVisible(active > 0);
    m_filterButton->setAccessibleName(active ? QString("Filter models, %1 set").arg(active) : QString("Filter models"));
    m_activeFilters->setText(m_filters.summary());
    const bool narrowed = std::any_of(m_models.cbegin(), m_models.cend(), [&](const QJsonObject &model) { return !m_filters.keeps(model, available); });
    QString count = narrowed ? QString("%1 of %2 shown").arg(shown).arg(m_models.size()) : countOf(shown, "model");
    if (!m_query.isEmpty()) count += QString(" for “%1”").arg(m_query);
    m_resultCount->setText(count);
    m_listHeader->setVisible(shown > 0);
    m_listRule->setVisible(shown > 0);
    m_empty->setVisible(shown == 0 && !m_searching);
    if (m_models.isEmpty()) m_empty->setContent("No models found", "Try another search or task, or refresh to try again.");
    else m_empty->setContent("No matching models", "Change the filters or load more results.");
    m_loadMore->setVisible(m_hasMore);
    m_compareTray->setVisible(!m_compared.isEmpty());
    m_compareCount->setText(m_compared.size() == 1 ? QString("1 of 3 selected · Select one more to compare") : QString("%1 of 3 models selected").arg(m_compared.size()));
    m_compareButton->setEnabled(m_compared.size() >= 2);
    updateCompareAvailability();
    updateFitBadges();
    m_rowHost->updateGeometry();
}

void ModelHubPanel::toggleComparison(const QString &repo, bool checked) {
    if (!checked) {
        m_compared.remove(repo);
        m_comparisonData.remove(repo);
    } else if (m_compared.size() < 3) {
        m_compared.insert(repo);
        for (const auto &model : m_models) if (repoId(model) == repo) m_comparisonData.insert(repo, model);
    }
    else { status("Compare up to three models. Remove one to add another."); renderCards(); return; }
    m_compareTray->setVisible(!m_compared.isEmpty());
    m_compareCount->setText(m_compared.size() == 1 ? QString("1 of 3 selected · Select one more to compare") : QString("%1 of 3 models selected").arg(m_compared.size()));
    m_compareButton->setEnabled(m_compared.size() >= 2);
    updateCompareAvailability();
}

// A full comparison (three models) disables every other Compare button and says why, before any click.
void ModelHubPanel::updateCompareAvailability() {
    auto apply = [this](QPushButton *button, const QString &repo) {
        const bool full = m_compared.size() >= 3 && !m_compared.contains(repo);
        button->setEnabled(!full);
        button->setToolTip(full ? QString("Compare holds three models. Remove one to add another.") : QString("Select up to three models to compare"));
    };
    for (auto *button : findChildren<QPushButton *>("hubCardCompare")) apply(button, button->property("hubRepo").toString());
    for (auto *button : findChildren<QPushButton *>("hubDetailCompare")) apply(button, m_detailRepo);
}

void ModelHubPanel::showComparison() {
    if (m_compared.size() < 2) return;
    SettingsDetailDialog dialog(this);
    dialog.setObjectName("hubCompareDialog");
    dialog.setWindowTitle("Compare models");
    dialog.setMinimumSize(720, 480);
    dialog.resize(std::clamp(window()->width() - 80, 760, 1100), std::clamp(window()->height() - 80, 500, 800));
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(24, 22, 24, 20);
    layout->setSpacing(16);
    dialogHeading(layout, "Compare models", &dialog);
    layout->addWidget(label("Reported specifications for your shortlist. Memory figures use an FP16 weight assumption.", "hubMeta", &dialog));
    QStringList repos = m_compared.values();
    repos.sort();
    auto *body = new QWidget(&dialog);
    auto *grid = new QGridLayout(body);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(0);
    grid->setColumnMinimumWidth(0, 120);
    {
        // The caption cell carries the header divider too, so the line runs under the whole header row.
        auto *caption = new QFrame(body);
        caption->setObjectName("hubComparisonHeader");
        auto *captionLayout = new QVBoxLayout(caption);
        captionLayout->setContentsMargins(0, 10, 12, 18);
        auto *text = label("Model", "hubSmallMeta", caption);
        text->setMinimumHeight(25);   // centred on the publisher avatar beside it
        text->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        captionLayout->addWidget(text);
        captionLayout->addStretch();
        grid->addWidget(caption, 0, 0);
    }
    const QStringList fields = {"Parameters", "Max. context", "Repository size", "Weights", "License", "Task", "Weight formats", "Languages"};
    for (int row = 0; row < fields.size(); ++row) {
        auto *cell = new QFrame(body);
        cell->setObjectName("hubComparisonCell");
        auto *cellLayout = new QVBoxLayout(cell);
        cellLayout->setContentsMargins(0, 15, 12, 15);
        cellLayout->addWidget(label(fields[row], "hubMeta", cell));
        grid->addWidget(cell, row + 1, 0);
    }
    for (int column = 0; column < repos.size(); ++column) {
        const auto repo = repos[column];
        QJsonObject model = m_metadata.value(repo);
        if (model.isEmpty()) {
            for (const auto &entry : m_models) if (repoId(entry) == repo) model = entry;
        }
        if (model.isEmpty()) model = m_comparisonData.value(repo);
        auto *header = new QFrame(body);
        header->setObjectName("hubComparisonHeader");
        auto *heading = new QVBoxLayout(header);
        heading->setContentsMargins(14, 10, 14, 18);
        heading->setSpacing(8);
        heading->addWidget(publisherRow(repo.section('/', 0, 0), header));
        auto *name = modelLink(repo, header);
        name->setObjectName("hubComparisonModelName");
        heading->addWidget(name);
        // Act on a model straight from the comparison: open its page, or download it from there.
        auto *actionCell = new QWidget(header);
        auto *actionRow = new QHBoxLayout(actionCell);
        actionRow->setContentsMargins(0, 2, 0, 0);
        actionRow->setSpacing(8);
        auto *view = new Button("View", actionCell);
        view->setObjectName("hubCompareView");
        view->setProperty("hubRepo", repo);
        view->setAccessibleName("View " + repo);
        connect(view, &QPushButton::clicked, &dialog, [this, &dialog, repo] { dialog.accept(); openDetails(repo); });
        const bool local = model.value("downloaded").toBool(), busy = downloading(repo);
        auto *download = new Button(local ? "Downloaded" : busy ? "Downloading…" : "Download", actionCell);
        download->setObjectName("hubCompareDownload");
        download->setProperty("hubRepo", repo);
        download->setAccessibleName("Download " + repo);
        download->setEnabled(!local && !busy);
        connect(download, &QPushButton::clicked, &dialog, [this, &dialog, repo] { dialog.accept(); openDetails(repo); startDownload(); });
        actionRow->addWidget(view);
        actionRow->addWidget(download);
        actionRow->addStretch();
        heading->addStretch();
        heading->addWidget(actionCell);   // on the header's bottom edge, level across columns
        connect(name, &QPushButton::clicked, &dialog, [this, &dialog, repo] {
            dialog.accept();
            openDetails(repo);
        });
        grid->addWidget(header, 0, column + 1);
        grid->setColumnStretch(column + 1, 1);
        const double parameters = model.value("parameters").toDouble();
        const auto weights = ModelFacts::weightFact(model);
        const QStringList values = {number(parameters), tokens(model.value("context_length")), bytes(model.value("total_bytes")),
            weights.value.isEmpty() ? QStringLiteral("Not reported") : weights.value + " (" + weights.label.toLower() + ")",
            known(model.value("license").toString()), known(taskName(model)), strings(model.value("formats")), strings(model.value("languages"))};
        for (int row = 0; row < values.size(); ++row) {
            auto *cell = new QFrame(body);
            cell->setObjectName("hubComparisonCell");
            auto *cellLayout = new QVBoxLayout(cell);
            cellLayout->setContentsMargins(14, 15, 14, 15);
            auto *value = label(values[row], "hubValue", cell);
            value->setTextInteractionFlags(Qt::TextSelectableByMouse);
            cellLayout->addWidget(value);
            grid->addWidget(cell, row + 1, column + 1);
        }
    }
    grid->setRowStretch(fields.size() + 1, 1);   // spare height goes below the table, never into the header row
    auto *scroll = qobject_cast<QScrollArea *>(scrollPage(body, &dialog));
    scroll->setObjectName("hubComparisonScroll");
    layout->addWidget(scroll, 1);
    layout->addWidget(label("Weight sizes exclude KV cache and runtime overhead. Check each model’s local setup for a context-specific estimate.", "hubSmallMeta", &dialog));
    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    auto *close = new Button("Close", &dialog);
    close->setObjectName("hubCloseComparison");
    connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    dialog.fitToContent(scroll, dialog.width(), dialogRoom(this));
    dialog.exec();
}

void ModelHubPanel::openDetails(const QString &repo) {
    status({});
    m_detailRepo = repo;
    m_detailData = m_metadata.value(repo);
    if (m_detailData.isEmpty()) for (const auto &entry : m_models) if (repoId(entry) == repo) m_detailData = entry;
    m_detailError.clear();
    m_detailLoading = true;
    const auto generation = ++m_detailGeneration;
    if (m_pages->currentIndex() == 0) {
        if (auto *list = qobject_cast<QScrollArea *>(m_pages->widget(0))) m_discoveryScroll = list->verticalScrollBar()->value();
        m_selectedRepo = repo;   // Back returns to this row, selected and focused
    }
    m_pages->setCurrentIndex(1);
    renderDetails();
    if (auto *scroll = qobject_cast<QScrollArea *>(m_pages->widget(1))) scroll->verticalScrollBar()->setValue(0);
    QUrlQuery query;
    query.addQueryItem("repo", repo);
    request("/models/hub-detail?" + query.toString(QUrl::FullyEncoded), [this, repo, generation](int code, const QJsonDocument &document) {
        if (generation != m_detailGeneration || repo != m_detailRepo) return;
        m_detailLoading = false;
        if (code == 200 && document.isObject()) {
            m_detailData = document.object();
            // Keep what the list knew and this reply leaves out (when the repository last changed, whether it is local).
            for (const auto &model : m_models)
                if (repoId(model) == repo)
                    for (auto it = model.constBegin(); it != model.constEnd(); ++it)
                        if (!m_detailData.contains(it.key())) m_detailData[it.key()] = it.value();
            m_metadata.insert(repo, m_detailData);
            for (auto &model : m_models) if (repoId(model) == repo) model = m_detailData;
        } else {
            m_detailError = document.object().value("detail").toString();
            if (m_detailError.isEmpty()) m_detailError = QString("Model metadata is unavailable (HTTP %1). Retry to reconnect.").arg(code);
        }
        renderDetails();
    });
    loadSimilar(repo, generation);
}

namespace {
// What a model is good for, from what the Hub reports: its task and its weight formats.
QStringList goodFor(const QJsonObject &model) {
    const QString task = model.value("pipeline_tag").toString();
    const auto formats = model.value("formats").toArray();
    QStringList uses;
    if (task == "text-generation") uses << "Chat and writing" << "Knowledge answers";
    else if (task == "image-text-to-text") uses << "Questions about images" << "Chat and writing";
    else if (task == "feature-extraction" || task == "sentence-similarity") uses << "Knowledge search" << "Similar text";
    else if (task == "text-ranking") uses << "Reranking search results";
    else if (task == "automatic-speech-recognition") uses << "Transcription";
    else if (task == "text-to-image") uses << "Images from prompts";
    if (formats.contains("gguf")) uses << "Local inference (llama.cpp)";
    if (formats.contains("safetensors") && (task == "text-generation" || task == "image-text-to-text")) uses << "LoRA training (torch)";
    return uses;
}
}

void ModelHubPanel::renderDetails() {
    const bool sameModel = m_renderedRepo == m_detailRepo;
    const int previousTab = sameModel && m_tabs ? m_tabs->currentIndex() : 0;
    const bool hadWeightChoices = sameModel && m_weight && m_weight->count() > 1;
    const QString previousWeight = sameModel && m_weight ? m_weight->currentText() : QString();
    const int previousContext = sameModel && m_context ? m_context->currentData().toInt() : 8192;
    m_renderedRepo = m_detailRepo;
    clearLayout(m_detailLayout);
    m_detailAction = nullptr;
    m_variantDownload = nullptr;
    m_detailDelete = nullptr;
    m_detailStatus = nullptr;
    m_detailProgress = nullptr;
    m_detailProgressText = nullptr;
    m_detailProgressBar = nullptr;
    m_detailCancel = nullptr;
    m_weight = nullptr;
    m_context = nullptr;
    m_estimate = nullptr;
    m_memoryBar = nullptr;
    m_memoryStatus = nullptr;
    m_estimateDetail = nullptr;
    m_detailDevice = nullptr;
    m_adapters = nullptr;
    m_detailGguf = nullptr;
    m_similarHost = nullptr;
    m_detailFit = nullptr;
    m_variantTable = nullptr;
    const QString adapterBase = adapterFor(m_detailData);

    // ---- Heading: Back and the page's actions, the name with its fit, one line of facts.
    m_page = new HubDetailPage(m_returnTo.isEmpty() ? QStringLiteral("Results") : m_returnTo, m_details);
    connect(m_page->backButton(), &QPushButton::clicked, this, &ModelHubPanel::goBack);
    auto *openHub = new Button("Hugging Face", m_page);
    openHub->setObjectName("hubOpenHub");
    openHub->setProperty("themeIcon", "external-link");
    openHub->setIcon(Theme::coloredIcon("external-link", QColor(Theme::textSecondary()), 14));
    openHub->setAccessibleName("Open " + m_detailRepo + " on Hugging Face");
    openHub->setToolTip("The publisher’s model card on huggingface.co");
    connect(openHub, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(publisherUrl(m_detailRepo)); });
    m_page->addAction(openHub);
    // Compare keeps its word; while the model is in the comparison it has an accent tint and text.
    auto *compare = new Button("Compare", m_page);
    compare->setObjectName("hubDetailCompare");
    compare->setCheckable(true);
    const auto markCompared = [compare](bool on) {
        compare->setChecked(on);
        compare->setProperty("accentOn", on);
        compare->setAccessibleName(on ? "Remove from comparison" : "Add to comparison");
        compare->update();
    };
    markCompared(m_compared.contains(m_detailRepo));
    connect(compare, &QPushButton::clicked, this, [this, compare, markCompared](bool checked) {
        toggleComparison(m_detailRepo, checked);
        const QSignalBlocker block(compare);
        markCompared(m_compared.contains(m_detailRepo));
    });
    QTimer::singleShot(0, this, &ModelHubPanel::updateCompareAvailability);
    m_page->addAction(compare);
    m_detailDelete = new Button("Delete from this computer", m_page);
    m_detailDelete->setObjectName("destructiveBtn");
    m_detailDelete->setToolTip("Remove the downloaded files for this model");
    connect(m_detailDelete, &QPushButton::clicked, this, &ModelHubPanel::deleteLocalModel);
    m_page->addAction(m_detailDelete);
    m_detailAction = new Button({}, m_page);
    m_detailAction->setObjectName("hubDownloadModel");
    m_detailAction->setProperty("primary", true);
    m_page->setTitle(m_detailRepo.section('/', 1), m_detailRepo);
    m_detailFit = UiKit::badge({}, "muted", m_page);   // MD3: an outlined Fits / Tight / Too big
    m_detailFit->hide();
    m_page->addBadge(m_detailFit);
    if (m_detailData.value("downloaded").toBool()) {
        auto *local = UiKit::tag("In library", "ok", m_page);
        local->setObjectName("hubLocalPill");
        local->setToolTip("In library");
        m_page->addBadge(local);
    }
    if (!adapterBase.isEmpty()) {
        auto *link = new Button("Adapter for " + adapterBase.section('/', -1), m_page);
        link->setObjectName("hubAdapterFor");
        link->setToolTip("Open " + adapterBase + ", the model this adapter changes");
        connect(link, &QPushButton::clicked, this, [this, adapterBase] { openDetails(adapterBase); });
        m_page->addBadge(link);
    }
    QStringList facts{m_detailRepo.section('/', 0, 0)};
    if (!taskName(m_detailData).isEmpty()) facts << taskName(m_detailData);
    if (!m_detailData.value("license").toString().isEmpty()) facts << m_detailData.value("license").toString();
    if (m_detailData.value("gated").toBool()) facts << "access on request";
    QString modified = m_detailData.value("last_modified").toString();
    if (modified.isEmpty())   // the page's own reply may leave it out; the list row had it
        for (const auto &entry : m_models) if (repoId(entry) == m_detailRepo) modified = entry.value("last_modified").toString();
    if (const auto changed = QDateTime::fromString(modified, Qt::ISODate); changed.isValid()) facts << "updated " + agoText(changed);
    m_page->setMeta(facts.join(" · "));

    // While this model downloads (or waits in the queue) its page shows the live progress.
    m_detailProgress = new QFrame(m_page);
    m_detailProgress->setObjectName("hubDetailDownload");
    auto *progressLayout = new QVBoxLayout(m_detailProgress);
    progressLayout->setContentsMargins(16, 12, 16, 12);
    progressLayout->setSpacing(8);
    auto *progressTop = new QHBoxLayout;
    progressTop->setSpacing(10);
    m_detailProgressText = label({}, "hubValue", m_detailProgress);
    progressTop->addWidget(m_detailProgressText, 1);
    auto *allDownloads = new Button("All downloads", m_detailProgress);
    connect(allDownloads, &QPushButton::clicked, this, &ModelHubPanel::downloadsRequested);
    progressTop->addWidget(allDownloads);
    m_detailCancel = new Button("Cancel download", m_detailProgress);
    m_detailCancel->setObjectName("hubDetailCancelDownload");
    connect(m_detailCancel, &QPushButton::clicked, this, [this] { if (m_downloads) m_downloads->cancel(m_detailRepo); });
    progressTop->addWidget(m_detailCancel);
    progressLayout->addLayout(progressTop);
    auto *detailBar = new ProgressBar(m_detailProgress);
    detailBar->setRange(0, 100);
    detailBar->setTextVisible(false);
    detailBar->setFixedHeight(5);
    detailBar->setAccessibleName("Download progress");
    m_detailProgressBar = detailBar;
    progressLayout->addWidget(detailBar);
    m_detailProgress->hide();
    m_page->band()->addWidget(m_detailProgress);
    m_detailStatus = label(m_detailLoading ? "Loading publisher metadata…" : m_detailError, "hubMeta", m_page);
    m_detailStatus->setVisible(m_detailLoading || !m_detailError.isEmpty());
    m_page->band()->addWidget(m_detailStatus);
    if (!m_detailError.isEmpty()) {
        auto *retry = new Button("Retry metadata", m_page);
        retry->setObjectName("hubRetryMetadata");
        connect(retry, &QPushButton::clicked, this, [this] { openDetails(m_detailRepo); });
        m_page->band()->addWidget(retry, 0, Qt::AlignLeft);
    }
    if (const QString reason = AdaptersTab::unavailable(m_detailData.value("adapter_kind").toString("peft"), m_detailData.value("adapter_files").toArray()); !adapterBase.isEmpty() && !reason.isEmpty())
        m_page->band()->addWidget(label(reason, "hubMeta", m_page));
    m_tabs = m_page->tabs();
    const auto inventory = m_detailData.value("files").toArray();
    // MD2: the variant to download sits in the header beside Download ("Whole repository" first, then each GGUF file).
    m_weight = new ComboBox(m_page);
    m_weight->setObjectName("hubEstimateWeight");
    m_weight->setAccessibleName("Weight variant");
    m_weight->addItem(adapterBase.isEmpty() ? "Whole repository" : "Adapter", -1.0);
    QList<QPair<QString, double>> variants;
    for (const auto &entry : inventory) {
        const auto file = entry.toObject();
        const auto path = file.value("path").toString();
        if (ModelFacts::isVariantFile(path)) {
            const auto quant = ModelFacts::quantLabel(path);
            const QString title = (quant.isEmpty() ? path.section('/', -1) : quant) + " · " + bytes(file.value("size_bytes"));
            m_weight->addItem(title, file.value("size_bytes").toDouble(-1));
            m_weight->setItemData(m_weight->count() - 1, path, Qt::ToolTipRole);
            variants.append({path, file.value("size_bytes").toDouble(-1)});
        }
    }
    const int weightIndex = m_weight->findText(previousWeight);
    if (weightIndex >= 0 && (hadWeightChoices || m_weight->count() == 1)) m_weight->setCurrentIndex(weightIndex);
    else if (m_weight->count() > 1 && adapterBase.isEmpty()) m_weight->setCurrentIndex(1 + ModelFacts::preferredVariant(variants));
    m_weight->setVisible(m_weight->count() > 1);   // a repository without GGUF files has nothing to choose
    m_page->addAction(m_weight);
    if (!adapterBase.isEmpty()) {
        m_detailGguf = new Button({}, m_page);
        m_detailGguf->setObjectName("hubDownloadGguf");
        m_detailGguf->setProperty("primary", m_detailData.value("adapter_kind").toString("peft") != "peft");
        connect(m_detailGguf, &QPushButton::clicked, this, &ModelHubPanel::ggufAdapterAction);
        m_page->addAction(m_detailGguf);
    }
    m_variantDownload = new Button("Download", m_page);
    m_variantDownload->setObjectName("hubDownloadVariant");
    m_variantDownload->setProperty("primary", true);
    m_variantDownload->setProperty("themeIcon", "download");
    m_variantDownload->setProperty("themeIconTone", "onAccent");
    m_variantDownload->setIcon(Theme::coloredIcon("download", QColor(Theme::accentText()), 14));
    m_variantDownload->setToolTip("Download only the selected GGUF file instead of the whole repository");
    connect(m_variantDownload, &QPushButton::clicked, this, &ModelHubPanel::startVariantDownload);
    m_page->addAction(m_variantDownload);
    m_page->addAction(m_detailAction);

    // ---- Overview: what it is and its variants on the left; the facts and this computer's estimate on the right.
    auto *overview = m_page->addTab("Overview");
    auto *overviewColumns = new QHBoxLayout;
    overviewColumns->setSpacing(24);
    auto *main = new QVBoxLayout;
    main->setSpacing(18);
    const QString about = description(m_detailData);
    auto *aboutText = label(about.isEmpty() ? QStringLiteral("The publisher reports no task for this model. Its model card on Hugging Face says what it is for.") : about,
                            "hubBody", m_page);
    main->addWidget(aboutText);
    {
        auto *variants = surface(m_page);
        auto *head = new QHBoxLayout;
        const QString device = m_telemetry.value("device").toString();
        head->addWidget(label(device.isEmpty() ? QStringLiteral("Weight variants") : "Weight variants on your " + device, "hubSectionTitle", variants->parentWidget()), 1);
        // The context the memory column assumes: a compact picker in the card's header (it was in "Your local setup").
        m_context = new ComboBox(variants->parentWidget());
        m_context->setObjectName("hubEstimateContext");
        m_context->setAccessibleName("Context for the memory estimate");
        const int maximum = m_detailData.value("context_length").toInt();
        for (const int context : {2048, 4096, 8192, 16384, 32768})
            if (maximum <= 0 || context <= maximum) m_context->addItem("Memory at " + QString::number(context / 1024) + "K context", context);
        if (m_context->count() == 0 && maximum > 0) m_context->addItem("Memory at " + QString::number(maximum) + " tokens", maximum);
        const int contextIndex = m_context->findData(previousContext);
        m_context->setCurrentIndex(contextIndex >= 0 ? contextIndex : std::min(1, m_context->count() - 1));
        head->addWidget(m_context);
        variants->addLayout(head);
        variants->parentWidget()->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
        m_variantTable = table({"Variant", "Download", "Memory", "Quality", "Fit"}, variants->parentWidget());
        UiKit::eyebrowHeader(m_variantTable->horizontalHeader());
        m_variantTable->setObjectName("hubVariantTable");
        m_variantTable->setMinimumHeight(0);
        m_variantTable->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_variantTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_variantTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int column = 1; column < 5; ++column) m_variantTable->horizontalHeader()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
        m_variantTable->horizontalHeaderItem(4)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        variants->addWidget(m_variantTable);
        // The estimate for the chosen variant: its verdict, the total and what it assumes.
        auto *estimate = new QHBoxLayout;
        estimate->setSpacing(8);
        m_memoryStatus = label("MEMORY ESTIMATE", "hubEstimateStatus", variants->parentWidget());
        m_memoryStatus->setWordWrap(false);
        estimate->addWidget(m_memoryStatus);
        m_estimate = label({}, "hubMemoryValue", variants->parentWidget());
        m_estimate->setObjectName("hubMemoryEstimate");
        m_estimate->setWordWrap(false);
        for (auto *part : {m_memoryStatus, m_estimate}) part->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);   // as wide as their text
        estimate->addWidget(m_estimate);
        estimate->addStretch(1);
        variants->addLayout(estimate);
        m_estimateDetail = label({}, "hubSmallMeta", variants->parentWidget());
        variants->addWidget(m_estimateDetail);
        m_memoryBar = new MemoryBreakdown(variants->parentWidget());
        m_memoryBar->hide();   // the verdict and total say it; the bar went with the local-setup card (MD7)
        main->addWidget(variants->parentWidget());
    }
    if (const auto uses = goodFor(m_detailData); !uses.isEmpty()) {
        main->addWidget(label("Good for", "hubSectionTitle", m_page));
        auto *chips = new QHBoxLayout;
        chips->setSpacing(6);
        for (const auto &use : uses) chips->addWidget(pill(use, m_page, "hubGoodFor"));
        chips->addStretch();
        main->addLayout(chips);
    }
    main->addStretch();
    overviewColumns->addLayout(main, 1);

    auto *rail = new QWidget(m_page);
    rail->setObjectName("hubDetailRail");
    // At least 292px; wider when larger text needs it, so the estimate pickers never cut their choice short.
    rail->setMinimumWidth(292);
    rail->setMaximumWidth(340);
    rail->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    auto *railLayout = new QVBoxLayout(rail);
    railLayout->setContentsMargins(0, 0, 0, 0);
    railLayout->setSpacing(18);
    {
        // MD6: a flat column: the heading, then one row per fact with the value at the right and a divider under it.
        auto *glanceBox = new QWidget(rail);
        glanceBox->setObjectName("hubGlance");
        auto *glance = new QVBoxLayout(glanceBox);
        glance->setContentsMargins(0, 0, 0, 0);
        glance->setSpacing(0);
        auto *glanceTitle = label("At a glance", "hubGlanceTitle", glanceBox);
        glanceTitle->setContentsMargins(0, 0, 0, 8);
        glance->addWidget(glanceTitle);
        const QStringList formats = [&] {
            QStringList names;
            for (const auto &value : m_detailData.value("formats").toArray())
                names << (value.toString() == "gguf" ? QStringLiteral("GGUF") : value.toString() == "safetensors" ? QStringLiteral("Safetensors") : value.toString());
            return names;
        }();
        const QList<QPair<QString, QString>> rows{
            {"Parameters", m_detailData.value("parameters").toDouble() > 0 ? paramsText(m_detailData.value("parameters").toDouble()) : QStringLiteral("Not reported")},
            {"Context", tokens(m_detailData.value("context_length")) + (m_detailData.value("context_length").toDouble() > 0 ? " tokens" : "")},
            {"Architecture", known(m_detailData.value("architecture").toString())},
            {"Formats", formats.isEmpty() ? QStringLiteral("Not reported") : formats.join(", ")},
            {"License", known(m_detailData.value("license").toString())},
            {"Access", m_detailData.value("gated").toBool() ? QStringLiteral("Request access") : QStringLiteral("Public")},
            {"Downloads", countLabel(m_detailData.value("downloads").toDouble()) + " / month"},
            {"Likes", countLabel(m_detailData.value("likes").toDouble())}};
        for (int row = 0; row < rows.size(); ++row) {
            auto *line = new QWidget(glanceBox);
            line->setObjectName("hubGlanceRow");
            UiKit::setRowDivider(line);
            auto *lineLayout = new QHBoxLayout(line);
            lineLayout->setContentsMargins(0, 8, 0, 8);
            lineLayout->setSpacing(12);
            auto *key = label(rows[row].first, "hubGlanceKey", line);
            key->setWordWrap(false);
            key->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
            lineLayout->addWidget(key, 0, Qt::AlignTop);
            auto *value = label(rows[row].second, "hubValue", line);
            value->setTextInteractionFlags(Qt::TextSelectableByMouse);
            value->setAlignment(Qt::AlignRight | Qt::AlignTop);
            value->setProperty("unknown", rows[row].second.startsWith("Not reported"));
            lineLayout->addWidget(value, 1);
            glance->addWidget(line);
        }
        railLayout->addWidget(glanceBox);
    }
    connect(m_detailAction, &QPushButton::clicked, this, [this] {
        if (!adapterFor(m_detailData).isEmpty()) {
            if (m_detailData.value("downloaded").toBool()) emit adapterInLibraryRequested(m_detailData.value("adapter_id").toString());
            else startAdapterDownload();
        } else if (m_detailData.value("downloaded").toBool()) emit loadRequested(localId(m_detailRepo));
        else startDownload();
    });
    connect(m_weight, &QComboBox::currentIndexChanged, this, &ModelHubPanel::updateVariantAction);
    connect(m_weight, &QComboBox::currentIndexChanged, this, &ModelHubPanel::updateEstimate);
    connect(m_context, &QComboBox::currentIndexChanged, this, &ModelHubPanel::updateEstimate);
    auto *source = surface(rail, "Provenance");
    const QString revision = m_detailData.value("revision").toString();
    addSpec(source, "Revision", revision.isEmpty() ? "Not reported" : revision.left(12));
    auto *copy = new Button("Copy repository ID", source->parentWidget());
    copy->setFlat(true);
    copy->setObjectName("hubTextLink");
    connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(m_detailRepo); status("Repository ID copied."); });
    source->addWidget(copy);
    railLayout->addWidget(source->parentWidget());
    railLayout->addStretch();
    overviewColumns->addWidget(rail, 0, Qt::AlignTop);
    new PanelResizer(rail, Qt::LeftEdge, "modelDetail", {0, 292, 520, 420});
    overview->addLayout(overviewColumns);
    overview->addStretch();

    // ---- Files and variants
    auto *fileLayout = m_page->addTab("Files and variants");
    auto *fileBody = surface(m_page, "Files and weight variants");
    fileBody->addWidget(label(QString("%1 of %2 repository files shown. Download fetches the complete repository; “Download this variant” on Overview fetches one GGUF file.").arg(inventory.size()).arg(m_detailData.value("file_count").toInt()), "hubMeta", fileBody->parentWidget()));
    auto *fileTable = table({"File", "Size"}, fileBody->parentWidget());
    fileTable->setObjectName("hubFileTable");
    fileTable->setRowCount(inventory.size());
    fileTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    fileTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    for (int row = 0; row < inventory.size(); ++row) {
        fileTable->setItem(row, 0, new QTableWidgetItem(inventory[row].toObject().value("path").toString()));
        fileTable->setItem(row, 1, new QTableWidgetItem(bytes(inventory[row].toObject().value("size_bytes"))));
    }
    fileBody->addWidget(fileTable, 1);
    fileLayout->addWidget(fileBody->parentWidget());
    fileLayout->addStretch();

    // ---- Specifications
    auto *specLayout = m_page->addTab("Specifications");
    auto *specs = surface(m_page, "Model specifications");
    for (const auto &entry : QList<QPair<QString, QString>>{
             {"Source repository", m_detailRepo}, {"Revision", known(m_detailData.value("revision").toString())},
             {"Architecture", known(m_detailData.value("architecture").toString())},
             {"Task", known(taskName(m_detailData))}, {"Library", known(m_detailData.value("library_name").toString())},
             {"Languages", strings(m_detailData.value("languages"))}, {"Max. context", tokens(m_detailData.value("context_length"))},
             {"Weight formats", strings(m_detailData.value("formats"))}, {"Layers", number(m_detailData.value("layers").toDouble())},
             {"Hidden size", number(m_detailData.value("hidden_size").toDouble())},
             {"Attention heads", number(m_detailData.value("attention_heads").toDouble())}, {"KV heads", number(m_detailData.value("kv_heads").toDouble())}})
        addSpec(specs, entry.first, entry.second);
    specLayout->addWidget(specs->parentWidget());
    specLayout->addStretch();

    // ---- Evaluations
    auto *evaluationLayout = m_page->addTab("Evaluations");
    auto *evaluationBody = surface(m_page, "Evaluation snapshot");
    const auto metrics = m_detailData.value("evaluations").toArray();
    evaluationBody->addWidget(label(metrics.isEmpty() ? "No structured evaluation results were reported. The publisher’s model card may contain additional evaluation context." : "Publisher-reported results. Review dataset, method, prompt format and weight precision before comparing scores.", "hubBody", evaluationBody->parentWidget()));
    if (!metrics.isEmpty()) {
        auto *evaluationTable = table({"Dataset", "Metric", "Reported value"}, evaluationBody->parentWidget());
        evaluationTable->setObjectName("hubEvaluationTable");
        evaluationTable->setRowCount(metrics.size());
        for (int row = 0; row < metrics.size(); ++row) {
            const auto metric = metrics[row].toObject();
            evaluationTable->setItem(row, 0, new QTableWidgetItem(metric.value("dataset").toString()));
            evaluationTable->setItem(row, 1, new QTableWidgetItem(metric.value("metric").toString()));
            evaluationTable->setItem(row, 2, new QTableWidgetItem(metric.value("value").toString()));
        }
        evaluationBody->addWidget(evaluationTable, 1);
    }
    evaluationLayout->addWidget(evaluationBody->parentWidget());
    evaluationLayout->addStretch();

    // ---- Adapters: looked up when the tab is first opened.
    if (adapterBase.isEmpty()) {
        auto *adapterLayout = m_page->addTab("Adapters");
        m_adapters = new AdaptersTab(m_page);
        m_adapters->setBackendClient(m_client);
        m_adapters->setDownloadManager(m_downloads);
        connect(m_adapters, &AdaptersTab::openRepository, this, &ModelHubPanel::openDetails);
        connect(m_adapters, &AdaptersTab::openInLibrary, this, &ModelHubPanel::adapterInLibraryRequested);
        connect(m_adapters, &AdaptersTab::downloadRequested, this, &ModelHubPanel::confirmAdapterDownload);
        adapterLayout->addWidget(m_adapters);
        adapterLayout->addStretch();
        const int at = m_tabs->count() - 1;
        connect(m_tabs, &QTabWidget::currentChanged, m_adapters, [this, at, tab = m_adapters](int index) {
            if (index == at && !tab->loaded()) tab->load(m_detailRepo);
        });
    }

    // ---- Similar models
    auto *similarLayout = m_page->addTab("Similar models");
    m_similarHost = new QWidget(m_page);
    m_similarHost->setObjectName("hubSimilar");
    auto *similar = new QVBoxLayout(m_similarHost);
    similar->setContentsMargins(0, 0, 0, 0);
    similar->setSpacing(12);
    similarLayout->addWidget(m_similarHost);
    similarLayout->addStretch();

    m_tabs->setCurrentIndex(qBound(0, previousTab, m_tabs->count() - 1));
    m_detailLayout->addWidget(m_page);
    renderSimilar();
    updateEstimate();
    updateDownloadUi();
}

// Models like the open one: its family first (other sizes, instruct and quantized builds), topped
// up with popular models of the same task when the family is small. Two Hub searches at most.
void ModelHubPanel::loadSimilar(const QString &repo, quint64 generation) {
    m_similarFor = repo;
    m_similar.clear();
    m_similarNote.clear();
    m_similarLoading = true;
    if (!m_client || !m_client->isReady()) { m_similarLoading = false; return; }
    constexpr int shown = 6;
    const QString family = ModelFacts::familyQuery(repo);
    auto keep = [this, repo](const QJsonDocument &document) {
        if (!document.isArray()) return;
        for (const auto &value : document.array()) {
            const auto model = value.toObject();
            const auto id = repoId(model);
            if (id.isEmpty() || id.compare(repo, Qt::CaseInsensitive) == 0 || m_similar.size() >= shown) continue;
            const bool seen = std::any_of(m_similar.begin(), m_similar.end(),
                                          [&id](const QJsonObject &entry) { return repoId(entry).compare(id, Qt::CaseInsensitive) == 0; });
            if (!seen) m_similar.append(model);
        }
    };
    auto current = [this, repo, generation] { return generation == m_detailGeneration && repo == m_detailRepo; };
    auto byTask = [this, keep, current] {
        QString task = m_detailData.value("pipeline_tag").toString();
        if (task.isEmpty()) task = defaultHubTask;
        QUrlQuery query;
        query.addQueryItem("q", QString());
        query.addQueryItem("limit", QString::number(shown + 2));
        query.addQueryItem("task", task);
        const QString name = taskLabel(task);
        request("/models/discover?" + query.toString(QUrl::FullyEncoded), [this, keep, current, name](int code, const QJsonDocument &document) {
            if (!current()) return;
            const bool had = !m_similar.isEmpty();
            if (code == 200) keep(document);
            if (!had) m_similarNote = "Popular " + name.toLower() + " models";
            else if (m_similarNote.isEmpty()) m_similarNote = "Related models";
            m_similarLoading = false;
            renderSimilar();
        });
    };
    if (family.isEmpty()) { byTask(); return; }
    QUrlQuery query;
    query.addQueryItem("q", family);
    query.addQueryItem("limit", QString::number(shown * 2));
    request("/models/discover?" + query.toString(QUrl::FullyEncoded), [this, keep, current, byTask, family](int code, const QJsonDocument &document) {
        if (!current()) return;
        if (code == 200) keep(document);
        if (m_similar.size() >= 3) {
            m_similarNote = QString("Other versions and sizes of %1").arg(family);
            m_similarLoading = false;
            renderSimilar();
            return;
        }
        if (!m_similar.isEmpty()) m_similarNote = QString("Other versions of %1, and related models").arg(family);
        byTask();
    });
}

void ModelHubPanel::renderSimilar() {
    if (!m_similarHost) return;
    auto *layout = m_similarHost->layout();
    clearLayout(layout);
    const bool ours = m_similarFor.compare(m_detailRepo, Qt::CaseInsensitive) == 0;
    if (!ours) {
        m_similarHost->hide();
        return;
    }
    m_similarHost->show();
    auto *column = static_cast<QVBoxLayout *>(layout);
    auto *heading = new QVBoxLayout;
    heading->setSpacing(4);
    const QString what = m_similarLoading ? QStringLiteral("Finding similar models…")
        : m_similar.isEmpty() ? QStringLiteral("No similar models were found on the Hub.") : m_similarNote;
    auto *note = label(what, "hubMeta", m_similarHost);
    note->setObjectName("hubSimilarNote");
    heading->addWidget(note);
    column->addLayout(heading);
    if (m_similarLoading) return;
    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(12);
    constexpr int perRow = 3;
    for (int i = 0; i < m_similar.size(); ++i) {
        const auto model = m_similar[i];
        const auto repo = repoId(model);
        auto *card = new QFrame(m_similarHost);
        card->setObjectName("hubSimilarCard");
        card->setProperty("repo", repo);
        ClickSurface::install(card, [this, repo] { openDetails(repo); });
        auto *body = new QVBoxLayout(card);
        body->setContentsMargins(16, 14, 16, 12);
        body->setSpacing(8);
        auto *top = new QHBoxLayout;
        top->addWidget(publisherRow(repo.section('/', 0, 0), card), 1);
        if (model.value("downloaded").toBool()) top->addWidget(pill("✓ Local", card, "hubLocalPill"));
        body->addLayout(top);
        auto *name = modelLink(repo, card);
        name->setProperty("noFill", true);   // the card shows the hover, not a box around the name
        connect(name, &QPushButton::clicked, this, [this, repo] { openDetails(repo); });
        body->addWidget(name);
        QStringList tags;
        if (!taskName(model).isEmpty()) tags << taskName(model);
        if (model.value("parameters").toDouble() > 0) tags << number(model.value("parameters").toDouble());
        if (model.value("formats").toArray().contains("gguf")) tags << "GGUF";
        addPills(body, tags);
        body->addStretch();
        body->addWidget(label(countLabel(model.value("downloads").toDouble()) + " downloads  ·  " +
                              countLabel(model.value("likes").toDouble()) + " likes", "hubSmallMeta", card));
        grid->addWidget(card, i / perRow, i % perRow);
    }
    for (int c = 0; c < perRow; ++c) grid->setColumnStretch(c, 1);
    column->addLayout(grid);
}

// Back from a model page: to the list, or to the workspace that opened the page.
void ModelHubPanel::goBack() {
    if (m_pages->currentIndex() == 2) {   // Datasets: back from a dataset's page to the list
        if (m_datasetView->showingDetails()) m_datasetView->backToList();
        return;
    }
    const bool elsewhere = !m_returnTo.isEmpty() && m_pages->currentIndex() == 1;
    backToDiscovery();
    if (elsewhere) emit returnRequested();
}

void ModelHubPanel::backToDiscovery() {
    m_returnTo.clear();
    ++m_detailGeneration;
    status({});
    m_pages->setCurrentIndex(0);
    m_detailRepo.clear();
    m_detailAction = nullptr;
    m_variantDownload = nullptr;
    m_detailDelete = nullptr;
    m_detailStatus = nullptr;
    m_weight = nullptr;
    m_context = nullptr;
    m_estimate = nullptr;
    m_estimateDetail = nullptr;
    m_memoryBar = nullptr;
    m_memoryStatus = nullptr;
    m_detailDevice = nullptr;
    m_adapters = nullptr;
    m_detailGguf = nullptr;
    m_similarHost = nullptr;
    m_detailFit = nullptr;
    m_variantTable = nullptr;
    m_page = nullptr;
    m_tabs = nullptr;
    renderCards();
    updateDownloadUi();   // the strip returns for a download whose page was open
    // The cards were rebuilt while hidden; lay them out now so the old position exists again.
    auto *list = qobject_cast<QScrollArea *>(m_pages->widget(0));
    const int position = std::exchange(m_discoveryScroll, -1);
    if (list && position >= 0) {
        if (auto *body = list->widget(); body && body->layout()) body->layout()->activate();
        QScrollBar *bar = list->verticalScrollBar();
        bar->setValue(position);
        // Rebuilt cards keep settling for a moment (reflowed rows, wrapped text), and every
        // shrink of the range clamps the position. Hold it until the layout is stable.
        auto hold = std::make_shared<QMetaObject::Connection>();
        *hold = connect(bar, &QScrollBar::rangeChanged, bar, [bar, position](int, int maximum) {
            if (maximum >= position) bar->setValue(position);
        });
        QTimer::singleShot(0, bar, [bar, position] { bar->setValue(position); });
        QTimer::singleShot(400, bar, [hold] { QObject::disconnect(*hold); });
    }
    // Keyboard users land on the row they opened; otherwise on the search field.
    QWidget *row = nullptr;
    for (auto *candidate : m_rowHost->findChildren<QFrame *>("hubModelRow"))
        if (candidate->property("repo").toString() == m_selectedRepo) row = candidate;
    if (row) row->setFocus(Qt::OtherFocusReason);
    else m_search->setFocus(Qt::OtherFocusReason);
}

// Overview's variant table: every GGUF file (or the FP16 estimate) with its memory at the chosen context.
void ModelHubPanel::updateVariantTable() {
    if (!m_variantTable || !m_context) return;
    const double layers = m_detailData.value("layers").toDouble();
    const double heads = m_detailData.value("attention_heads").toDouble();
    const double kvHeads = m_detailData.value("kv_heads").toDouble(heads);
    const double hidden = m_detailData.value("hidden_size").toDouble();
    const double dimension = m_detailData.value("head_dim").toDouble(heads > 0 ? hidden / heads : 0);
    const bool cacheKnown = layers > 0 && kvHeads > 0 && dimension > 0;
    const double cache = cacheKnown ? 2 * 2 * layers * kvHeads * dimension * m_context->currentData().toDouble() : 0;
    const double available = availableMemory();
    QList<QPair<QString, double>> rows;
    for (const auto &entry : m_detailData.value("files").toArray()) {
        const auto file = entry.toObject();
        const auto path = file.value("path").toString();
        if (!ModelFacts::isVariantFile(path)) continue;
        const auto quant = ModelFacts::quantLabel(path);
        rows.append({quant.isEmpty() ? path.section('/', -1) : quant, file.value("size_bytes").toDouble(-1)});
    }
    const double parameters = m_detailData.value("parameters").toDouble();
    if (rows.isEmpty() && parameters > 0) rows.append({"FP16 (from the parameter count)", parameters * 2});
    if (auto *at = m_variantTable->parentWidget()->findChild<QLabel *>("hubVariantContext"))
        at->setText("Memory at " + m_context->currentText().section(' ', 0, 0) + " context");
    m_variantTable->setRowCount(rows.isEmpty() ? 1 : rows.size());
    if (rows.isEmpty()) {
        m_variantTable->setItem(0, 0, new QTableWidgetItem("No weight files or parameter count reported"));
        for (int column = 1; column < 5; ++column) m_variantTable->setItem(0, column, new QTableWidgetItem("—"));
    }
    // MD5: mono variant names, a quality word from the quant, the fit at the right, the chosen variant highlighted.
    const QString chosen = m_weight && m_weight->currentIndex() > 0 ? m_weight->currentText().section(" · ", 0, 0) : QString();
    QFont mono(Theme::monoFont());
    mono.setPixelSize(qMax(11, fontInfo().pixelSize() - 1));
    for (int row = 0; row < rows.size(); ++row) {
        const double size = rows[row].second;
        const double memory = size > 0 ? size + cache : 0;
        auto fit = ModelFacts::memoryFit(memory, available);
        if (!cacheKnown && fit != ModelFacts::Fit::TooLarge) fit = ModelFacts::Fit::Unknown;
        auto *name = new QTableWidgetItem(rows[row].first);
        name->setFont(mono);
        m_variantTable->setItem(row, 0, name);
        m_variantTable->setItem(row, 1, new QTableWidgetItem(size > 0 ? ModelCard::formatBytes(static_cast<qint64>(size)) : QStringLiteral("—")));
        m_variantTable->setItem(row, 2, new QTableWidgetItem(memory > 0 ? (cacheKnown ? "" : "≥ ") + ModelCard::formatBytes(static_cast<qint64>(memory)) : QStringLiteral("—")));
        auto *verdict = new QTableWidgetItem(fitWord(fit));
        const QString state = fitState(fit);
        verdict->setForeground(QColor(state == "ok" ? Theme::statusSuccess() : state == "warn" ? Theme::statusWarning()
                                      : state == "error" ? Theme::statusError() : Theme::textMuted()));
        verdict->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        const QString quality = ModelFacts::quantQuality(rows[row].first);
        m_variantTable->setItem(row, 3, new QTableWidgetItem(quality.isEmpty() ? QStringLiteral("—") : quality));
        m_variantTable->setItem(row, 4, verdict);
        if (!chosen.isEmpty() && rows[row].first == chosen)
            for (int column = 0; column < 5; ++column) m_variantTable->item(row, column)->setBackground(QColor(Theme::surfaceFillHover()));
    }
    m_variantTable->resizeRowsToContents();
    m_variantTable->setFixedHeight(m_variantTable->horizontalHeader()->sizeHint().height() + m_variantTable->verticalHeader()->length() + 4);
}

void ModelHubPanel::updateEstimate() {
    updateVariantTable();
    if (!m_estimate || !m_weight || !m_context || !m_estimateDetail || !m_memoryBar) return;
    const double parameters = m_detailData.value("parameters").toDouble();
    double weightBytes = m_weight->currentData().toDouble();
    const bool fp16 = m_weight->currentIndex() == 0;
    if (fp16 && parameters > 0) weightBytes = parameters * 2;
    auto *bar = static_cast<MemoryBreakdown *>(m_memoryBar);
    if (weightBytes <= 0) {
        m_estimate->setText("Not available");
        m_estimateDetail->setText("The publisher has not reported a usable weight size or parameter count.");
        m_memoryStatus->setText("MEMORY ESTIMATE");
        bar->setValues(0, 0, 0);
        return;
    }
    const double layers = m_detailData.value("layers").toDouble();
    const double heads = m_detailData.value("attention_heads").toDouble();
    const double kvHeads = m_detailData.value("kv_heads").toDouble(heads);
    const double hidden = m_detailData.value("hidden_size").toDouble();
    const double dimension = m_detailData.value("head_dim").toDouble(heads > 0 ? hidden / heads : 0);
    const bool cacheKnown = layers > 0 && kvHeads > 0 && dimension > 0;
    const double cache = cacheKnown ? 2 * 2 * layers * kvHeads * dimension * m_context->currentData().toDouble() : 0;
    const auto total = static_cast<qint64>(weightBytes + cache);
    const double capacity = m_telemetry.value("total_bytes").toDouble();
    m_estimate->setText((cacheKnown ? "" : "≥ ") + ModelCard::formatBytes(total));
    QString explanation = fp16 ? "FP16 weight assumption. " : "Selected weight file. ";
    explanation += cacheKnown ? "Includes an estimated FP16 KV cache for one sequence. Allow additional runtime memory." : "KV cache is unknown. Allow additional cache and runtime memory.";
    // Every device gets a verdict: NVIDIA VRAM, Apple unified memory and plain system RAM all
    // report total and used bytes. Without a known KV cache only "too large" can be said for sure.
    const bool gpu = isGraphicsCard(m_telemetry.value("accelerator").toString());
    const double available = m_telemetry.value("used_bytes").isDouble() ? capacity - m_telemetry.value("used_bytes").toDouble() : 0;
    auto fit = ModelFacts::memoryFit(static_cast<double>(total), available);
    if (!cacheKnown && fit != ModelFacts::Fit::TooLarge) fit = ModelFacts::Fit::Unknown;
    m_memoryStatus->setText(ModelFacts::fitText(fit, gpu));
    m_memoryStatus->setProperty("warning", fit == ModelFacts::Fit::Tight);
    m_memoryStatus->setProperty("state", fit == ModelFacts::Fit::Fits ? "ok" : fit == ModelFacts::Fit::TooLarge ? "error" : "");
    if (available > 0)
        explanation += QString(" Compared with %1 free of %2 %3.").arg(ModelCard::formatBytes(static_cast<qint64>(available)), bytes(m_telemetry.value("total_bytes")),
                                                                       gpu ? QStringLiteral("GPU memory") : m_telemetry.value("kind").toString());
    explanation += " This is an estimate, not a guarantee.";
    m_memoryStatus->style()->unpolish(m_memoryStatus);
    m_memoryStatus->style()->polish(m_memoryStatus);
    m_estimateDetail->setText(explanation);
    if (m_detailFit) {
        UiKit::setBadge(m_detailFit, fitWord(fit), fit == ModelFacts::Fit::Unknown ? QStringLiteral("muted") : fitState(fit));
        m_detailFit->setVisible(fit != ModelFacts::Fit::Unknown);
        m_detailFit->setToolTip(ModelFacts::fitText(fit, gpu) + " with the selected weights at " + m_context->currentText().section(' ', 2, 2) + " context");
    }
    bar->setValues(weightBytes, cache, capacity);
    bar->setAccessibleDescription(QString("Weights %1, KV cache %2, device capacity %3").arg(ModelCard::formatBytes(static_cast<qint64>(weightBytes)), cacheKnown ? ModelCard::formatBytes(static_cast<qint64>(cache)) : "unknown", bytes(m_telemetry.value("total_bytes"))));
}

void ModelHubPanel::updateDeviceUi() {
    const bool measured = !m_telemetry.isEmpty();
    m_device->setText(measured ? known(m_telemetry.value("device").toString()) : m_deviceLoading ? "Reading your hardware…" : "Hardware readings unavailable");
    const double total = m_telemetry.value("total_bytes").toDouble();
    const bool hasMemory = total > 0 && m_telemetry.value("used_bytes").isDouble();
    const QString kind = m_telemetry.value("kind").toString();
    const QString memory = kind == "VRAM" ? QString("GPU memory") : kind.isEmpty() ? QString("memory") : kind.toLower();
    m_deviceUsage->setVisible(hasMemory);
    m_deviceMeta->setVisible(total > 0);
    m_deviceFree->setVisible(hasMemory || !measured);
    // One word for the memory: "GPU" (VRAM), "unified" (Apple's "Unified/system RAM"), "RAM", or plain "memory".
    const QString word = kind == "VRAM" ? QString("GPU") : kind.contains("unified", Qt::CaseInsensitive) ? QString("unified")
                       : kind.contains("RAM", Qt::CaseInsensitive) ? QString("RAM") : QString("memory");
    if (total > 0) m_deviceMeta->setText(bytes(m_telemetry.value("total_bytes")) + " " + word);
    if (hasMemory) {
        const double used = m_telemetry.value("used_bytes").toDouble();
        m_deviceUsage->setValue(qBound(0, qRound(used / total * 100), 100));
        const QString sentence = QString("%1 of %2 %3 in use").arg(bytes(m_telemetry.value("used_bytes")), bytes(m_telemetry.value("total_bytes")), memory).simplified();
        m_deviceUsage->setToolTip(sentence);
        m_deviceUsage->setAccessibleDescription(sentence);
        m_deviceFree->setText(ModelCard::formatBytes(static_cast<qint64>(std::max(0.0, total - used))) + " free");
        m_deviceFree->setToolTip(sentence);
    } else m_deviceFree->setText(m_deviceLoading ? "Updating…" : measured ? QString() : "Memory unavailable");
    m_deviceButton->setEnabled(true);
    if (m_detailDevice) m_detailDevice->setText(measured ? known(m_telemetry.value("device").toString()) + "\n" + bytes(m_telemetry.value("total_bytes")) + " " + m_telemetry.value("kind").toString() : "Device measurements unavailable");
    updateFitBadges();
    updateEstimate();
    emit deviceUpdated();
}

// Each row's verdict against memory free right now; telemetry refreshes it without rebuilding the rows.
void ModelHubPanel::updateFitBadges() {
    if (!m_rowHost) return;
    const double available = availableMemory();
    for (auto *row : m_rowHost->findChildren<QFrame *>("hubModelRow")) {
        QLabel *badge = nullptr;
        for (auto *candidate : row->findChildren<QLabel *>()) if (candidate->property("hubFit").toBool()) badge = candidate;
        if (!badge) continue;
        const auto model = row->property("hubModel").toJsonObject();
        const auto fit = ModelFacts::memoryFit(ModelFacts::cardMemoryNeeded(model), available);
        UiKit::setBadge(badge, fitWord(fit), fit == ModelFacts::Fit::Unknown ? QStringLiteral("muted") : fitState(fit));
        const QString note = ModelFacts::fitNote(model, available);
        badge->setToolTip(note.isEmpty() ? QStringLiteral("Not enough is known to say whether it fits.")
                                         : note + ". Estimated from the parameter count; the model's page has the exact figure.");
        badge->setAccessibleName("On this PC: " + badge->text());
    }
}

void ModelHubPanel::refreshDevice() {
    if (m_deviceLoading) return;
    if (!m_client || !m_client->isReady()) {
        m_deviceError = "Connect to the backend to read device information.";
        updateDeviceUi();
        return;
    }
    m_deviceLoading = true;
    m_deviceError.clear();
    updateDeviceUi();
    request("/training/telemetry", [this](int code, const QJsonDocument &document) {
        m_deviceLoading = false;
        if (code != 200 || !document.isObject()) {
            m_telemetry = {};
            m_deviceError = "Device readings could not be refreshed. Try again.";
        } else m_telemetry = document.object();
        updateDeviceUi();
    });
}

void ModelHubPanel::showDeviceDetails() {
    SettingsDetailDialog dialog(this);
    dialog.setObjectName("hubDeviceDialog");
    dialog.setWindowTitle("Your device");
    dialog.resize(580, 480);
    dialog.setMinimumWidth(480);
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(24, 22, 24, 20);
    layout->setSpacing(16);
    dialogHeading(layout, "Your device", &dialog);
    layout->addWidget(label("What this computer can run, measured now.", "hubMeta", &dialog));
    auto *statusText = label({}, "hubSmallMeta", &dialog);
    statusText->setObjectName("hubDeviceReadingsStatus");
    layout->addWidget(statusText);
    auto *body = new QWidget(&dialog);
    auto *fields = new QVBoxLayout(body);
    fields->setContentsMargins(0, 0, 0, 0);
    fields->setSpacing(0);
    auto *deviceScroll = qobject_cast<QScrollArea *>(scrollPage(body, &dialog));
    layout->addWidget(deviceScroll, 1);
    auto *actions = new QHBoxLayout;
    auto *refresh = new Button("Refresh readings", &dialog);
    refresh->setObjectName("hubRefreshDevice");
    actions->addWidget(refresh);
    actions->addStretch();   // the heading's × closes the window; no second Close here
    layout->addLayout(actions);
    auto render = [this, fields, refresh, statusText] {
        clearLayout(fields);
        refresh->setEnabled(!m_deviceLoading && m_client && m_client->isReady());
        statusText->setText(m_deviceLoading ? "Refreshing readings…" : m_deviceError.isEmpty() ? "Device-wide readings include memory used by other processes." : m_deviceError);
        const double total = m_telemetry.value("total_bytes").toDouble();
        const double used = m_telemetry.value("used_bytes").toDouble();
        auto scalar = [this](const QString &key, const QString &suffix) {
            const auto value = m_telemetry.value(key);
            return value.isDouble() ? QString::number(value.toDouble(), 'f', 0) + suffix : QString("Not reported");
        };
        // Plain names; a reading the system does not report is left out rather than listed as missing.
        const bool gpu = isGraphicsCard(m_telemetry.value("accelerator").toString());
        const QString kind = m_telemetry.value("kind").toString();
        for (const auto &entry : QList<QPair<QString, QString>>{
                 {gpu ? "Graphics card" : "Chip", known(m_telemetry.value("device").toString())},
                 {"Memory type", kind == "VRAM" ? QString("GPU memory (VRAM)") : known(kind)},
                 {"Total memory", bytes(m_telemetry.value("total_bytes"))},
                 {"Memory in use", bytes(m_telemetry.value("used_bytes"))},
                 {"Available memory", total > 0 && m_telemetry.value("used_bytes").isDouble() ? ModelCard::formatBytes(static_cast<qint64>(std::max(0.0, total - used))) : "Not reported"},
                 {"CPU threads", scalar("cpu_count", "")}, {"GPU utilization", scalar("utilization_percent", "%")},
                 {"CPU utilization", scalar("cpu_percent", "%")}, {"Temperature", scalar("temperature_c", " °C")}})
            if (entry.second != "Not reported") addSpec(fields, entry.first, entry.second);
        fields->addStretch();
    };
    connect(this, &ModelHubPanel::deviceUpdated, &dialog, render);
    connect(refresh, &QPushButton::clicked, this, &ModelHubPanel::refreshDevice);
    render();
    dialog.fitToContent(deviceScroll, dialog.width(), dialogRoom(this));
    refreshDevice();
    dialog.exec();
}

void ModelHubPanel::setDownloadManager(DownloadManager *manager) {
    if (!manager || manager == m_downloads) return;
    if (m_downloads) {
        disconnect(m_downloads, nullptr, this, nullptr);
        if (m_downloads->parent() == this) m_downloads->deleteLater();
    }
    m_downloads = manager;
    if (m_client) m_downloads->setBackendClient(m_client);
    connect(m_downloads, &DownloadManager::changed, this, &ModelHubPanel::updateDownloadUi);
    connect(m_downloads, &DownloadManager::finished, this, &ModelHubPanel::onDownloadFinished);
    connect(m_downloads, &DownloadManager::notice, this, [this](const QString &message, bool error) {
        status(message, error ? "error" : QString());
    });
    updateDownloadUi();
}

// An adapter file inside a model's own repository downloads without making the model incomplete.
bool ModelHubPanel::downloadingModel(const QString &repo) const {
    return downloading(repo) && m_downloads->find(repo)->adapterBase.isEmpty();
}

bool ModelHubPanel::downloading(const QString &repo) const {
    return m_downloads && m_downloads->isPending(repo);
}

void ModelHubPanel::startDownload() {
    if (m_detailRepo.isEmpty() || !m_client || !m_client->isReady() || downloading(m_detailRepo)) return;
    const auto *active = m_downloads->activeItem();
    QString message = QString("Download the complete repository %1?\n\nRepository size: %2\nAll repository files will be downloaded to the shared Hugging Face cache.\nReview the publisher’s license and access terms before downloading.")
        .arg(m_detailRepo, bytes(m_detailData.value("total_bytes")));
    if (active) message += QString("\n\n%1 is downloading now. This one starts when it finishes.").arg(active->repo);
    if (!Ui::confirmAction(this, "Download repository", message, "Download repository")) return;
    m_downloads->enqueue(m_detailRepo);
    status(active ? QString("Queued %1. Follow it in Downloads.").arg(m_detailRepo) : QString());
}

void ModelHubPanel::ggufAdapterAction() {
    const auto files = m_detailData.value("adapter_files").toArray();
    const QString repo = m_detailRepo;
    const QString path = files.size() == 1 ? files.first().toObject().value("path").toString() : AdapterDialogs::chooseFile(this, repo, files);
    if (path.isEmpty() || repo != m_detailRepo) return;
    for (const auto &value : m_detailData.value("adapter_files").toArray()) {
        const auto file = value.toObject();
        if (file.value("path").toString() != path) continue;
        if (file.value("downloaded").toBool()) emit adapterInLibraryRequested(file.value("adapter_id").toString());
        else startAdapterDownload(path);
        return;
    }
}

void ModelHubPanel::startAdapterDownload(const QString &file) {
    const QString repo = m_detailRepo, base = adapterFor(m_detailData);
    if (repo.isEmpty() || !m_client || !m_client->isReady() || downloading(repo)) return;
    const QString weights = file.isEmpty() ? QStringLiteral("adapter_model.safetensors") : file;
    QJsonValue size;
    for (const auto &entry : m_detailData.value("files").toArray())
        if (entry.toObject().value("path").toString() == weights) size = entry.toObject().value("size_bytes");
    // Whether its model is here already, and how large it is if not.
    QUrlQuery query;
    query.addQueryItem("repo", base);
    query.addQueryItem("limit", "1");
    for (auto *button : {m_detailAction, m_detailGguf}) if (button) button->setEnabled(false);
    m_client->get("/adapters/hub?" + query.toString(QUrl::FullyEncoded),
                  [guard = QPointer<ModelHubPanel>(this), repo, file, size](int code, const QJsonDocument &document) {
        if (!guard || guard->m_detailRepo != repo) return;
        guard->updateDownloadUi();
        if (code == 200) guard->confirmAdapterDownload(repo, file, size, document.object());
        else guard->status("Could not check this adapter's model. " + document.object().value("detail").toString(), "error");
    });
}

void ModelHubPanel::confirmAdapterDownload(const QString &repo, const QString &file, const QJsonValue &size, const QJsonObject &state) {
    const QString base = state.value("base").toString();
    if (base.isEmpty() || !m_downloads || downloading(repo)) return;
    QString message = QString("Download the adapter %1 for %2?\n\nSize: %3\nReview the publisher’s license and access terms first.")
        .arg(file.isEmpty() ? repo : file.section('/', -1) + " from " + repo, base, bytes(size));
    if (!file.isEmpty()) {   // llama.cpp applies it to a GGUF model; the original weights are no use to it
        message += "\n\nIt works with GGUF versions of " + base + ".";
        if (!state.value("base_gguf").toBool()) message += " You do not have one yet: download one before you use the adapter.";
        if (Ui::confirmAction(this, "Download adapter", message, "Download adapter")) m_downloads->enqueueAdapter(repo, base, file);
        return;
    }
    if (state.value("base_downloaded").toBool() || (downloading(base) && m_downloads->find(base)->file.isEmpty())) {
        if (Ui::confirmAction(this, "Download adapter", message, "Download adapter")) m_downloads->enqueueAdapter(repo, base);
        return;
    }
    if (state.value("base_gguf_converts").toBool()) {
        message += "\n\nIt should run on your GGUF version of " + base + ". A few adapters need the original weights instead.";
        if (Ui::confirmAction(this, "Download adapter", message, "Download adapter")) m_downloads->enqueueAdapter(repo, base);
        return;
    }
    const auto baseSize = state.value("base_bytes");
    message += QString("\n\nThe adapter needs the original weights of %1, which are not on this computer (%2). A GGUF version also works for Llama, Mistral, Qwen 2 and 3, Gemma 2 and 3, and Phi-3 models.")
        .arg(base, baseSize.isDouble() ? bytes(baseSize) : QString("size unknown"));
    if (downloading(base)) {   // one GGUF file of it: a repository downloads once at a time
        message += "\n\nA file from that repository is downloading now. Download the original weights once it has finished.";
        if (Ui::confirmAction(this, "Download adapter", message, "Adapter only")) m_downloads->enqueueAdapter(repo, base);
        return;
    }
    Ui::MessageDialog dialog(this, "Download adapter", message, "Download both");
    bool alone = false;
    connect(dialog.addChoice("Adapter only"), &QPushButton::clicked, &dialog, [&] { alone = true; dialog.accept(); });
    if (dialog.exec() != QDialog::Accepted) return;
    if (!alone) m_downloads->enqueue(base);
    m_downloads->enqueueAdapter(repo, base);
}

// The selected weight variant's file, when it is a single GGUF file ("" for the FP16 estimate).
void ModelHubPanel::updateVariantAction() {
    if (!m_variantDownload || !m_weight) return;
    const QString file = m_weight->currentIndex() > 0 ? m_weight->currentData(Qt::ToolTipRole).toString() : QString();
    const bool local = m_detailData.value("downloaded").toBool();
    // One orange action in the header: the chosen file's "Download  2.5 GB", or the repository's own action
    // (Download repository, Queue download, Load in Conversation) when the whole repository is chosen or it is local.
    const bool variant = !file.isEmpty() && !downloading(m_detailRepo) && !local;
    m_variantDownload->setVisible(variant);
    m_variantDownload->setEnabled(!m_deleting && !m_detailLoading && m_detailError.isEmpty());
    const double size = m_weight->currentData().toDouble();
    m_variantDownload->setText(size > 0 ? "Download  " + ModelCard::formatBytes(static_cast<qint64>(size)) : QStringLiteral("Download"));
    m_variantDownload->setAccessibleName("Download " + m_weight->currentText().section(" · ", 0, 0));
    if (m_detailAction && variant) m_detailAction->setVisible(false);
}

void ModelHubPanel::startVariantDownload() {
    if (!m_weight || m_detailRepo.isEmpty() || !m_client || !m_client->isReady() || downloading(m_detailRepo)) return;
    const QString file = m_weight->currentIndex() > 0 ? m_weight->currentData(Qt::ToolTipRole).toString() : QString();
    if (file.isEmpty()) return;
    const auto *active = m_downloads->activeItem();
    QString message = QString("Download only %1 from %2?\n\nSize: %3\nIt replaces any other variant of this model already downloaded; the repository's other files are not fetched.\nReview the publisher’s license and access terms before downloading.")
        .arg(file, m_detailRepo, m_weight->currentText().section(" · ", 1));
    if (active) message += QString("\n\n%1 is downloading now. This one starts when it finishes.").arg(active->repo);
    if (!Ui::confirmAction(this, "Download variant", message, "Download variant")) return;
    m_downloads->enqueue(m_detailRepo, file);
    status(active ? QString("Queued %1. Follow it in Downloads.").arg(m_detailRepo) : QString());
}

void ModelHubPanel::cancelDownload() {
    if (const auto *active = m_downloads->activeItem()) m_downloads->cancel(active->repo);
}

void ModelHubPanel::onDownloadFinished(const QString &repo, bool success, const QString &message) {
    const auto *item = m_downloads->find(repo);
    const bool adapter = item && !item->adapterBase.isEmpty();
    const bool gguf = adapter && !item->file.isEmpty();
    const bool cancelled = !success && m_downloads->find(repo) && m_downloads->find(repo)->state == DownloadManager::State::Cancelled;
    if (success && adapter) {
        // A GGUF file is one of several, and may even sit in the model's own repository: its state is looked up.
        if (!gguf && m_metadata.contains(repo)) m_metadata[repo]["downloaded"] = true;
        if (!gguf && m_detailRepo.compare(repo, Qt::CaseInsensitive) == 0) m_detailData["downloaded"] = true;
        refreshLocalState();   // for the adapter's id
        emit downloadFinished(true);
    } else if (success) {
        for (auto &entry : m_models) if (repoId(entry).compare(repo, Qt::CaseInsensitive) == 0) entry["downloaded"] = true;
        if (m_metadata.contains(repo)) m_metadata[repo]["downloaded"] = true;
        if (m_detailRepo.compare(repo, Qt::CaseInsensitive) == 0) m_detailData["downloaded"] = true;
        emit modelsChanged();
        emit downloadFinished(true);
    } else if (!cancelled) emit downloadFinished(false);
    emit downloadActivity(repo, success ? "Completed" : cancelled ? "Cancelled" : "Failed", message);
    const QString text = success && adapter ? QString("%1 downloaded. Find it in Library → Adapters.").arg(gguf ? item->file.section('/', -1) : repo)
                       : success ? QString("%1 downloaded and available in Library.").arg(repo)
                       : cancelled ? QString("Download of %1 cancelled. Partial files were removed.").arg(repo)
                                   : QString("Download of %1 failed. %2").arg(repo, message);
    status(text, success ? "ok" : "error");
    updateDownloadUi();
    if (m_pages->currentIndex() == 0) renderCards();
}

void ModelHubPanel::updateDownloadUi() {
    using State = DownloadManager::State;
    const auto *active = m_downloads ? m_downloads->activeItem() : nullptr;
    const int queued = m_downloads ? m_downloads->pendingCount() - (active ? 1 : 0) : 0;
    // The downloading model's own page shows its progress once, in the page; the strip covers the rest.
    const bool ownPage = active && m_pages->currentIndex() == 1 && active->repo.compare(m_detailRepo, Qt::CaseInsensitive) == 0;
    m_downloadStrip->setVisible(active != nullptr && !ownPage);
    if (active) {
        const int progress = qBound(0, static_cast<int>(active->progress), 100);
        QString text = active->state == State::Cancelling ? "Cancelling " + active->repo + "…"
                     : active->state == State::Starting ? "Starting " + active->repo + "…"
                     : QString("%1 · %2% · %3 / %4").arg(active->repo).arg(progress)
                           .arg(ModelCard::formatBytes(active->bytesDone), ModelCard::formatBytes(active->bytesTotal));
        const QString rate = DownloadManager::formatRate(active->bytesPerSecond);
        if (!rate.isEmpty() && active->state == State::Running) text += " · " + rate;
        if (queued > 0) text += QString(" · %1 queued").arg(queued);
        m_downloadText->setText(text);
        m_progress->setValue(progress);
        m_cancelButton->setEnabled(active->state != State::Cancelling);
        m_cancelButton->setText(active->state == State::Cancelling ? "Cancelling…" : "Cancel download");
    }
    const auto *item = m_downloads && !m_detailRepo.isEmpty() && m_downloads->isPending(m_detailRepo) ? m_downloads->find(m_detailRepo) : nullptr;
    if (m_detailProgress) {
        m_detailProgress->setVisible(item != nullptr);
        if (item) {
            const int progress = qBound(0, static_cast<int>(item->progress), 100);
            QString text;
            switch (item->state) {
            case State::Queued: text = "Queued — starts when the current download finishes"; break;
            case State::Starting: text = "Starting download…"; break;
            case State::Cancelling: text = "Cancelling and removing partial files…"; break;
            default: {
                // Say which file when it is only one adapter of this repository, not the repository itself.
                const QString what = item->adapterBase.isEmpty() || item->file.isEmpty() ? QString() : " " + item->file.section('/', -1);
                QStringList parts{"Downloading" + what + QString(" · %1%").arg(progress)};
                if (item->bytesTotal > 0) parts << ModelCard::formatBytes(item->bytesDone) + " of " + ModelCard::formatBytes(item->bytesTotal);
                const QString rate = DownloadManager::formatRate(item->bytesPerSecond);
                if (!rate.isEmpty()) parts << rate;
                const QString eta = DownloadManager::formatEta(*item);
                if (!eta.isEmpty()) parts << eta;
                text = parts.join(" · ");
                if (item->message.startsWith("Connection") || item->message.startsWith("Resuming")) text += "\n" + item->message;
            }
            }
            m_detailProgressText->setText(text);
            m_detailProgressBar->setVisible(item->state != State::Queued);
            m_detailProgressBar->setValue(progress);
            m_detailCancel->setEnabled(item->state != State::Cancelling);
            m_detailCancel->setText(item->state == State::Queued ? "Remove from queue" : item->state == State::Cancelling ? "Cancelling…" : "Cancel download");
        }
    }
    if (m_detailAction) {
        const bool local = m_detailData.value("downloaded").toBool();
        const bool adapter = !adapterFor(m_detailData).isEmpty();
        m_detailAction->setText(local ? (adapter ? "Open in Library" : "Load in Conversation")
                                : item ? (item->state == State::Queued ? "Queued" : QString("Downloading %1%").arg(qBound(0, int(item->progress), 100)))
                                : m_downloads && m_downloads->activeItem() ? "Queue download" : adapter ? "Download adapter" : "Download repository");
        m_detailAction->setEnabled(!m_deleting && (local || (!item && !m_detailLoading && m_detailError.isEmpty())));
        const bool offered = !adapter || m_detailData.value("adapter_kind").toString("peft") == "peft";
        m_detailAction->setVisible(offered && (local || !item));   // while it downloads, the progress panel replaces it
    }
    if (m_detailGguf) {
        const auto files = m_detailData.value("adapter_files").toArray();
        const bool local = files.size() == 1 && files.first().toObject().value("downloaded").toBool();
        const bool only = m_detailData.value("adapter_kind").toString("peft") != "peft";   // no standard adapter beside it
        m_detailGguf->setText(files.size() > 1 ? QString("Choose GGUF file…")
                              : local ? QString(only ? "Open in Library" : "Open GGUF in Library")
                                      : QString(only ? "Download adapter" : "Download GGUF"));
        m_detailGguf->setVisible(!files.isEmpty() && !item);
        m_detailGguf->setEnabled(!m_detailLoading && m_detailError.isEmpty());
    }
    updateVariantAction();
    if (m_detailDelete) {
        const bool local = m_detailData.value("downloaded").toBool() && adapterFor(m_detailData).isEmpty();   // Library deletes adapters
        m_detailDelete->setVisible(local);
        m_detailDelete->setEnabled(local && !m_deleting);
        m_detailDelete->setText(m_deleting ? "Deleting…" : "Delete from this computer");
    }
}

void ModelHubPanel::deleteLocalModel() {
    if (m_deleting || !m_client || !m_client->isReady() || m_detailRepo.isEmpty()) return;
    const QJsonObject record = m_localModels.value(m_detailRepo.toLower());
    const QString id = record.value("id").toString(localId(m_detailRepo));
    const QString ref = record.value("ref").toString(m_detailRepo);
    const double sizeMb = record.value("size_mb").toDouble();
    // Adapters are trained against a base model; say how many this would orphan.
    QPointer<ModelHubPanel> guard(this);
    m_client->get("/adapters", [guard, id, ref, sizeMb](int code, const QJsonDocument &document) {
        if (!guard) return;
        int dependents = 0;
        if (code == 200 && document.isArray()) {
            for (const auto &entry : document.array()) {
                if (entry.toObject().value("meta").toObject().value("format").toString() == "gguf") continue;   // runs on any GGUF model it fits
                const QString base = entry.toObject().value("base_model").toString();
                if (!base.isEmpty() && (base == id || base.compare(ref, Qt::CaseInsensitive) == 0)) ++dependents;
            }
        }
        guard->confirmAndDelete(id, sizeMb, dependents);
    });
}

void ModelHubPanel::confirmAndDelete(const QString &id, double sizeMb, int dependentAdapters) {
    if (m_deleting || !m_client || !m_client->isReady()) return;
    const QString repo = m_detailRepo;
    const QString size = ModelCard::formatSizeMb(sizeMb);
    QString message = QString("Delete “%1” from this computer?\n\nThis removes its downloaded files").arg(repo);
    message += size == "-" ? "." : QString(" and frees about %1.").arg(size);
    message += "\n\nIt is stored in the shared Hugging Face cache, so other tools that use that cache will lose it too.";
    if (dependentAdapters > 0)
        message += QString("\n\n%1 adapter%2 trained on it will stop working until you download it again.")
                       .arg(dependentAdapters).arg(dependentAdapters == 1 ? "" : "s");
    message += "\n\nYou can download it again from this page.";
    if (!Ui::confirmRemoval(this, "Delete model?", message)) return;

    m_deleting = true;
    updateDownloadUi();
    status(QString("Deleting “%1”…").arg(repo));
    QPointer<ModelHubPanel> guard(this);
    m_client->remove("/models/" + id, [guard, id, repo, size](int code, const QJsonDocument &document) {
        if (!guard) return;
        guard->m_deleting = false;
        if (code == 204 || code == 404) {
            for (auto &entry : guard->m_models) if (repoId(entry).compare(repo, Qt::CaseInsensitive) == 0) entry["downloaded"] = false;
            if (guard->m_metadata.contains(repo)) guard->m_metadata[repo]["downloaded"] = false;
            if (guard->m_detailRepo == repo) guard->m_detailData["downloaded"] = false;
            guard->m_localModels.remove(repo.toLower());
            guard->status(code == 404 ? QString("“%1” was already removed.").arg(repo)
                          : size == "-" ? QString("Deleted “%1”.").arg(repo)
                                        : QString("Deleted “%1”. Freed about %2.").arg(repo, size), "ok");
            if (code == 204) emit guard->modelRemoved(id);
            emit guard->modelsChanged();
        } else {
            const QString detail = document.object().value("detail").toString();
            guard->status(detail.isEmpty() ? QString("Could not delete (HTTP %1).").arg(code)
                                           : QString("Could not delete: %1").arg(detail), "error");
        }
        guard->updateDownloadUi();
    });
}

void ModelHubPanel::status(const QString &message, const QString &tone) {
    m_status->setText(message);
    m_status->setVisible(!message.isEmpty() && m_pages->currentIndex() != 2);   // model news stays off the Datasets view
    applyStatusTone(m_status, tone);
}

QString ModelHubPanel::settingsJson() const {
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"lastSearch", m_search->text()}}).toJson(QJsonDocument::Compact));
}

void ModelHubPanel::applySettingsJson(const QString &json) {
    const auto document = QJsonDocument::fromJson(json.toUtf8());
    if (!document.isObject()) return;
    const QSignalBlocker block(m_search);   // the next search reads it; restoring is not typing
    m_search->setText(document.object().value("lastSearch").toString());
}
