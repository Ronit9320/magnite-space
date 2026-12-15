#include "panels/datasetimportdialog.h"

#include "backend_client.h"
#include "dataset_downloads.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/button.h"
#include "widgets/combobox.h"
#include "widgets/progressbar.h"
#include "widgets/spinbox.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStyle>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

namespace {
constexpr int DefaultRowCap = 10000;
const QStringList DatasetSuffixes{"jsonl", "ndjson", "json", "csv", "txt", "parquet", "pq"};

QLabel *text(const QString &value, const char *name, QWidget *parent) {
    auto *label = new QLabel(value, parent);
    label->setObjectName(name);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    return label;
}

QString quote(QString value) {
    value = value.simplified();
    if (value.size() > 90) value = value.left(89).trimmed() + QStringLiteral("…");
    return QStringLiteral("“") + value + QStringLiteral("”");
}

QString bytesText(double bytes) {
    return QLocale().formattedDataSize(qint64(bytes), 1, QLocale::DataSizeTraditionalFormat);
}

QString compactCount(double value) {
    if (value >= 1e6) return QString::number(value / 1e6, 'f', value >= 1e7 ? 0 : 1) + "M";
    if (value >= 1e3) return QString::number(value / 1e3, 'f', value >= 1e4 ? 0 : 1) + "K";
    return QString::number(qint64(value));
}
}

bool DatasetImportDialog::isDatasetFile(const QString &path) {
    return DatasetSuffixes.contains(QFileInfo(path).suffix().toLower());
}

DatasetImportDialog::DatasetImportDialog(BackendClient *client, DatasetDownloads *downloads, QWidget *parent)
    : SettingsDetailDialog(parent), m_client(client), m_downloads(downloads) {
    setObjectName("datasetImportDialog");
    setWindowTitle("Add a dataset");
    setModal(true);
    setAcceptDrops(true);
    setAttribute(Qt::WA_DeleteOnClose);
    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(250);
    connect(m_previewTimer, &QTimer::timeout, this, &DatasetImportDialog::loadPreview);
    build();
    if (m_downloads) connect(m_downloads, &DatasetDownloads::changed, this, &DatasetImportDialog::watchJob);
}

QString DatasetImportDialog::samplesText(const QJsonArray &samples) {
    QStringList lines;
    for (const auto &value : samples) {
        const auto row = value.toObject();
        if (!row.contains("messages")) { lines << quote(row.value("text").toString()); continue; }
        QString system, prompt, reply;
        for (const auto &turn : row.value("messages").toArray()) {
            const auto message = turn.toObject();
            const auto role = message.value("role").toString();
            if (role == "system" && system.isEmpty()) system = message.value("content").toString();
            if (role == "user" && prompt.isEmpty()) prompt = message.value("content").toString();
            if (role == "assistant") reply = message.value("content").toString();
        }
        lines << (system.isEmpty() ? QString() : "[" + quote(system) + "] ") + quote(prompt) + QStringLiteral(" → ") + quote(reply);
    }
    return lines.join('\n');
}

QString DatasetImportDialog::defaultHubName(const QString &repo, const QString &config, const QString &split) {
    QString name = repo.section('/', -1);
    if (!config.isEmpty() && config != "default") name += "-" + config;
    if (!split.isEmpty() && split != "train") name += "-" + split;
    return name;
}

void DatasetImportDialog::build() {
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(22, 20, 22, 18);
    outer->setSpacing(12);
    auto *header = new QWidget(this);
    header->setProperty("windowDragRegion", true);
    auto *heading = new QHBoxLayout(header);
    heading->setContentsMargins(0, 0, 0, 0);
    m_title = text("Add a dataset", "hubDialogTitle", header);
    heading->addWidget(m_title, 1);
    heading->addWidget(Ui::dialogCloseButton(this, header), 0, Qt::AlignTop);
    outer->addWidget(header);

    auto *tabs = new QHBoxLayout;
    tabs->setSpacing(2);
    m_tabs = new QButtonGroup(this);
    for (const auto &name : {QString("From a file"), QString("From Hugging Face"), QString("Paste text")}) {
        auto *tab = new QPushButton(name, this);
        tab->setObjectName("datasetSourceTab");
        tab->setCheckable(true);
        tab->setAccessibleName(name);
        tab->setCursor(Qt::PointingHandCursor);
        m_tabs->addButton(tab, m_tabs->buttons().size());
        tabs->addWidget(tab);
    }
    tabs->addStretch();
    outer->addLayout(tabs);
    connect(m_tabs, &QButtonGroup::idClicked, this, [this](int id) { setSource(Source(id)); });

    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName("datasetImportScroll");
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *body = new QWidget(m_scroll);
    auto *form = new QVBoxLayout(body);
    form->setContentsMargins(0, 2, 8, 4);
    form->setSpacing(14);
    m_scroll->setWidget(body);
    outer->addWidget(m_scroll, 1);

    // ---- File
    m_filePage = new QWidget(body);
    auto *file = new QVBoxLayout(m_filePage);
    file->setContentsMargins(0, 0, 0, 0);
    file->setSpacing(6);
    file->addWidget(text("JSONL, JSON, CSV, Parquet or plain text. You can also drop a file here.", "hubMeta", m_filePage));
    auto *fileRow = new QHBoxLayout;
    m_path = new QLineEdit(m_filePage);
    m_path->setObjectName("datasetImportPath");
    m_path->setAccessibleName("Dataset file");
    m_path->setPlaceholderText("Choose a dataset file");
    auto *browse = new Button("Browse…", m_filePage);
    browse->setAutoDefault(false);
    fileRow->addWidget(m_path, 1);
    fileRow->addWidget(browse);
    file->addLayout(fileRow);
    connect(browse, &QPushButton::clicked, this, &DatasetImportDialog::browse);
    connect(m_path, &QLineEdit::editingFinished, this, [this] { m_mappingChosen = false; schedulePreview(); });
    form->addWidget(m_filePage);

    // ---- Hugging Face
    m_hubPage = new QWidget(body);
    auto *hub = new QVBoxLayout(m_hubPage);
    hub->setContentsMargins(0, 0, 0, 0);
    hub->setSpacing(8);
    m_searchBox = new QWidget(m_hubPage);
    auto *searchBox = new QVBoxLayout(m_searchBox);
    searchBox->setContentsMargins(0, 0, 0, 0);
    searchBox->setSpacing(8);
    auto *searchRow = new QHBoxLayout;
    m_hubSearch = new QLineEdit(m_hubPage);
    m_hubSearch->setObjectName("datasetHubSearch");
    m_hubSearch->setAccessibleName("Search Hugging Face datasets");
    m_hubSearch->setPlaceholderText("Search datasets, e.g. alpaca, ultrachat, or org/name");
    m_hubSearch->setClearButtonEnabled(true);
    m_hubSearch->addAction(Theme::coloredIcon("search", QColor(Theme::textMuted()), 16), QLineEdit::LeadingPosition);
    auto *search = new Button("Search", m_hubPage);
    search->setAutoDefault(false);
    searchRow->addWidget(m_hubSearch, 1);
    searchRow->addWidget(search);
    searchBox->addLayout(searchRow);
    m_hubResults = new QListWidget(m_hubPage);
    m_hubResults->setObjectName("datasetHubResults");
    m_hubResults->setAccessibleName("Hugging Face datasets");
    m_hubResults->setFixedHeight(168);
    m_hubResults->setWordWrap(true);
    searchBox->addWidget(m_hubResults);
    hub->addWidget(m_searchBox);
    m_chosenBox = new QFrame(m_hubPage);
    m_chosenBox->setObjectName("datasetLocalRow");
    auto *chosen = new QHBoxLayout(m_chosenBox);
    chosen->setContentsMargins(14, 10, 10, 10);
    auto *chosenTexts = new QVBoxLayout;
    chosenTexts->setSpacing(2);
    m_hubRepo = text({}, "hubSmallTitle", m_chosenBox);
    m_hubRepo->setObjectName("datasetChosenTitle");
    m_hubRepoMeta = text({}, "hubMeta", m_chosenBox);
    chosenTexts->addWidget(m_hubRepo);
    chosenTexts->addWidget(m_hubRepoMeta);
    chosen->addLayout(chosenTexts, 1);
    auto *change = new Button("Change", m_chosenBox);
    change->setObjectName("datasetChangeRepo");
    change->setAutoDefault(false);
    connect(change, &QPushButton::clicked, this, [this] {
        m_chosenBox->hide();
        m_searchBox->show();
        m_hubSearch->setFocus();
        if (m_hubResults->count() == 0) searchHub();
        refit();
    });
    chosen->addWidget(change, 0, Qt::AlignVCenter);
    m_chosenBox->hide();
    hub->addWidget(m_chosenBox);
    m_splitCaption = text("Subset and split", "hubMeta", m_hubPage);
    m_splitCaption->hide();
    hub->addWidget(m_splitCaption);
    m_split = new ComboBox(m_hubPage);
    m_splitCaption->setBuddy(m_split);
    m_split->setObjectName("datasetHubSplit");
    m_split->setAccessibleName("Subset and split");
    m_split->setProperty("fitPopupToRows", true);
    m_split->hide();
    hub->addWidget(m_split);
    connect(search, &QPushButton::clicked, this, &DatasetImportDialog::searchHub);
    connect(m_hubSearch, &QLineEdit::returnPressed, this, &DatasetImportDialog::searchHub);
    connect(m_hubResults, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        if (item && !m_busy) chooseRepo(item->data(Qt::UserRole).toString());
    });
    connect(m_split, &QComboBox::currentIndexChanged, this, [this] {
        const auto parts = m_split->currentData().toStringList();
        if (parts.size() < 3) return;
        const qint64 rows = parts[2].toLongLong();
        m_limit->setChecked(rows > DefaultRowCap);
        m_maxRows->setValue(rows > DefaultRowCap ? DefaultRowCap : int(qMax<qint64>(1, rows)));
        setDefaultName(defaultHubName(m_repo, parts[0], parts[1]));
        m_mappingChosen = false;
        schedulePreview();
    });
    form->addWidget(m_hubPage);

    // ---- Paste
    m_pastePage = new QWidget(body);
    auto *paste = new QVBoxLayout(m_pastePage);
    paste->setContentsMargins(0, 0, 0, 0);
    paste->setSpacing(6);
    m_paste = new QPlainTextEdit(m_pastePage);
    m_paste->setObjectName("datasetPasteText");
    m_paste->setAccessibleName("Dataset text");
    m_paste->setPlaceholderText("Paste paragraphs of text, JSON lines or CSV rows");
    m_paste->setMinimumHeight(160);
    paste->addWidget(m_paste);
    auto *pasteRow = new QHBoxLayout;
    auto *formatLabel = text("Format", "hubMeta", m_pastePage);
    m_pasteFormat = new ComboBox(m_pastePage);
    m_pasteFormat->setObjectName("datasetPasteFormat");
    m_pasteFormat->setAccessibleName("Pasted text format");
    m_pasteFormat->addItem("Plain text (one sample per paragraph)", "text");
    m_pasteFormat->addItem("JSON lines", "jsonl");
    m_pasteFormat->addItem("CSV with a header row", "csv");
    formatLabel->setBuddy(m_pasteFormat);
    pasteRow->addWidget(formatLabel);
    pasteRow->addWidget(m_pasteFormat, 1);
    paste->addLayout(pasteRow);
    connect(m_paste, &QPlainTextEdit::textChanged, this, &DatasetImportDialog::updateAction);
    form->addWidget(m_pastePage);

    // ---- Mapping and preview (file and Hub)
    m_mappingSection = new QWidget(body);
    auto *mapping = new QVBoxLayout(m_mappingSection);
    mapping->setContentsMargins(0, 0, 0, 0);
    mapping->setSpacing(8);
    mapping->addWidget(text("What to train on", "hubSectionTitle", m_mappingSection));
    m_detected = text({}, "hubMeta", m_mappingSection);
    mapping->addWidget(m_detected);
    m_columnsGrid = new QGridLayout;
    m_columnsGrid->setHorizontalSpacing(12);
    m_columnsGrid->setVerticalSpacing(4);
    auto field = [this](int row, int column, const QString &title, const char *name, ComboBox **out) {
        auto *caption = text(title, "hubMeta", m_mappingSection);
        auto *combo = new ComboBox(m_mappingSection);
        combo->setObjectName(name);
        combo->setAccessibleName(title);
        combo->setProperty("fitPopupToRows", true);
        caption->setBuddy(combo);
        m_columnsGrid->addWidget(caption, row * 2, column);
        m_columnsGrid->addWidget(combo, row * 2 + 1, column);
        m_columnsGrid->setColumnStretch(column, 1);
        *out = combo;
        connect(combo, &QComboBox::activated, this, [this] { m_mappingChosen = true; schedulePreview(); });
    };
    field(0, 0, "Format", "datasetMappingKind", &m_kind);
    m_kind->addItem("Automatic", "auto");
    m_kind->addItem("Prompt and response columns", "prompt_response");
    m_kind->addItem("One text column", "text");
    m_kind->addItem("A chat column (list of turns)", "messages");
    connect(m_kind, &QComboBox::activated, this, &DatasetImportDialog::updateMappingFields);
    field(1, 0, "Prompt column", "datasetMappingPrompt", &m_prompt);
    field(1, 1, "Response column", "datasetMappingResponse", &m_response);
    field(2, 0, "System prompt column (optional)", "datasetMappingSystem", &m_system);
    field(1, 0, "Text column", "datasetMappingText", &m_text);
    field(1, 0, "Chat column", "datasetMappingMessages", &m_messages);
    mapping->addLayout(m_columnsGrid);
    mapping->addWidget(text("Preview", "hubSmallTitle", m_mappingSection));
    m_preview = text({}, "hubCallout", m_mappingSection);
    m_preview->setObjectName("datasetImportPreview");
    m_preview->setProperty("hubCallout", true);
    mapping->addWidget(m_preview);
    form->addWidget(m_mappingSection);

    // ---- Rows and name
    m_limitRow = new QWidget(body);
    auto *limit = new QHBoxLayout(m_limitRow);
    limit->setContentsMargins(0, 0, 0, 0);
    m_limit = new QCheckBox("Keep only the first", m_limitRow);
    m_limit->setObjectName("datasetLimitRows");
    m_maxRows = new SpinBox(m_limitRow);
    m_maxRows->setObjectName("datasetMaxRows");
    m_maxRows->setAccessibleName("Maximum rows");
    m_maxRows->setRange(1, 10000000);
    m_maxRows->setGroupSeparatorShown(true);
    m_maxRows->setValue(DefaultRowCap);
    limit->addWidget(m_limit);
    limit->addWidget(m_maxRows);
    limit->addWidget(text("rows", "hubMeta", m_limitRow));
    limit->addStretch();
    // Editing the number turns the cap on; the box stays editable either way.
    connect(m_maxRows, &QSpinBox::valueChanged, this, [this] { if (m_maxRows->hasFocus()) m_limit->setChecked(true); });
    form->addWidget(m_limitRow);
    auto *nameBox = new QVBoxLayout;
    nameBox->setSpacing(4);
    auto *nameLabel = text("Dataset name", "hubMeta", body);
    m_name = new QLineEdit(body);
    m_name->setObjectName("datasetImportName");
    m_name->setAccessibleName("Dataset name");
    m_name->setMaxLength(160);
    nameLabel->setBuddy(m_name);
    nameBox->addWidget(nameLabel);
    nameBox->addWidget(m_name);
    form->addLayout(nameBox);
    connect(m_name, &QLineEdit::textEdited, this, [this] { m_nameEdited = true; updateAction(); });
    form->addStretch();

    // ---- Status and actions (outside the scroll, always visible)
    auto *statusRow = new QHBoxLayout;
    m_status = text({}, "statusLabel", this);
    m_status->setObjectName("statusLabel");
    m_status->hide();
    m_statusLink = new Button("Open dataset page", this);
    m_statusLink->setObjectName("datasetStatusLink");
    m_statusLink->setAutoDefault(false);
    m_statusLink->hide();
    connect(m_statusLink, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl(m_statusUrl)); });
    statusRow->addWidget(m_status, 1);
    statusRow->addWidget(m_statusLink, 0, Qt::AlignTop);
    outer->addLayout(statusRow);
    m_progress = new ProgressBar(this);
    m_progress->setObjectName("datasetImportProgress");
    m_progress->setRange(0, 100);
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(5);
    m_progress->hide();
    outer->addWidget(m_progress);
    auto *actions = new QHBoxLayout;
    actions->addStretch();
    m_close = new Button("Cancel", this);
    m_close->setAutoDefault(false);
    connect(m_close, &QPushButton::clicked, this, &QDialog::reject);
    m_action = new Button("Import", this);
    m_action->setObjectName("datasetImportAction");
    m_action->setProperty("primary", true);
    m_action->setDefault(true);
    connect(m_action, &QPushButton::clicked, this, &DatasetImportDialog::submit);
    actions->addWidget(m_close);
    actions->addWidget(m_action);
    outer->addLayout(actions);
    updateMappingFields();
}

void DatasetImportDialog::setSource(Source source) {
    m_source = source;
    if (auto *tab = m_tabs->button(int(source))) tab->setChecked(true);
    m_filePage->setVisible(source == Source::File);
    m_hubPage->setVisible(source == Source::Hub);
    m_pastePage->setVisible(source == Source::Paste);
    m_limitRow->setVisible(source != Source::Paste);
    m_action->setText(source == Source::Hub ? "Download" : "Import");
    if (source == Source::Paste && !m_nameEdited && m_name->text().isEmpty()) m_name->setText("Pasted text");
    m_info = {};
    m_mappingSection->hide();
    showStatus({});
    if (source == Source::File && !m_path->text().isEmpty()) schedulePreview();
    if (source == Source::Hub && m_hubResults->count() == 0) searchHub();
    if (source == Source::Hub && !m_repo.isEmpty() && m_split->count()) schedulePreview();
    updateAction();
    refit();
}

void DatasetImportDialog::openLink(const QString &path) {
    m_link = true;
    openFile(path);
    for (auto *tab : m_tabs->buttons()) tab->hide();   // one file, one way
    m_title->setText("Link a dataset");
    m_limitRow->hide();
    m_action->setText("Link dataset");
}

void DatasetImportDialog::openFile(const QString &path) {
    setSource(Source::File);
    if (path.isEmpty()) { show(); browse(); return; }
    m_path->setText(path);
    m_nameEdited = false;
    setDefaultName(QFileInfo(path).completeBaseName());
    m_mappingChosen = false;
    loadPreview();
    show();
}

void DatasetImportDialog::openHub(const QString &repo) {
    if (!repo.isEmpty()) {
        m_hubSearch->setText(repo);
        m_repo.clear();
    }
    setSource(Source::Hub);
    if (!repo.isEmpty()) chooseRepo(repo);
    show();
    m_hubSearch->setFocus();
}

void DatasetImportDialog::openPaste() {
    setSource(Source::Paste);
    show();
    m_paste->setFocus();
}

void DatasetImportDialog::browse() {
    const auto path = QFileDialog::getOpenFileName(this, "Import dataset", QFileInfo(m_path->text()).path(),
        "Datasets (*.jsonl *.ndjson *.json *.csv *.parquet *.txt);;All files (*)");
    if (path.isEmpty()) return;
    m_path->setText(path);
    m_nameEdited = false;
    setDefaultName(QFileInfo(path).completeBaseName());
    m_mappingChosen = false;
    loadPreview();
}

void DatasetImportDialog::dragEnterEvent(QDragEnterEvent *event) {
    const auto urls = event->mimeData()->urls();
    if (!m_busy && urls.size() == 1 && urls.first().isLocalFile()) event->acceptProposedAction();
}

void DatasetImportDialog::dropEvent(QDropEvent *event) {
    const auto urls = event->mimeData()->urls();
    if (urls.isEmpty() || !urls.first().isLocalFile()) return;
    event->acceptProposedAction();
    openFile(urls.first().toLocalFile());
}

void DatasetImportDialog::searchHub() {
    if (!m_client || !m_client->isReady()) { showStatus("The backend is not ready yet.", "error"); return; }
    const auto query = m_hubSearch->text().trimmed();
    const int generation = ++m_searchGeneration;
    showStatus(query.isEmpty() ? "Loading popular datasets…" : "Searching Hugging Face…");
    QUrlQuery params;
    params.addQueryItem("q", query);
    params.addQueryItem("limit", "30");
    QPointer<DatasetImportDialog> self(this);
    m_client->get("/datasets/hub/search?" + params.toString(QUrl::FullyEncoded), [self, generation, query](int status, const QJsonDocument &doc) {
        if (!self || generation != self->m_searchGeneration) return;
        if (status != 200 || !doc.isArray()) {
            self->showStatus(DatasetDownloads::errorText(status, doc), "error");
            return;
        }
        const QSignalBlocker block(self->m_hubResults);
        self->m_hubResults->clear();
        for (const auto &value : doc.array()) {
            const auto item = value.toObject();
            QStringList facts{"↓ " + compactCount(item.value("downloads").toDouble())};
            if (!item.value("size_category").toString().isEmpty()) facts << item.value("size_category").toString() + " rows";
            if (!item.value("license").toString().isEmpty()) facts << item.value("license").toString();
            if (item.value("gated").toBool()) facts << "gated: needs access";
            const auto repo = item.value("repo").toString();
            const auto pretty = item.value("pretty_name").toString().trimmed();
            const auto title = pretty.isEmpty() ? repo.section('/', 1) : pretty;
            auto *row = new QListWidgetItem(title + "\n" + repo + " · " + facts.join(" · "), self->m_hubResults);
            row->setData(Qt::UserRole, repo);
            row->setData(Qt::UserRole + 1, title);
            row->setToolTip(item.value("repo").toString());
        }
        if (self->m_hubResults->count() == 0)
            self->showStatus(query.contains('/') ? QString() : "No datasets match. Try other words.", "warn");
        else self->showStatus({});
        // An exact ID typed in the box opens directly even when search ranks it lower.
        if (query.contains('/') && self->m_repo.isEmpty()) self->chooseRepo(query);
    });
}

void DatasetImportDialog::chooseRepo(const QString &repo) {
    if (repo.isEmpty() || !m_client) return;
    m_repo = repo;
    QString title = repo.section('/', 1);
    for (int i = 0; i < m_hubResults->count(); ++i)
        if (m_hubResults->item(i)->data(Qt::UserRole).toString() == repo) title = m_hubResults->item(i)->data(Qt::UserRole + 1).toString();
    m_hubRepo->setText(title);
    m_hubRepoMeta->setText(repo);
    m_searchBox->hide();
    m_chosenBox->show();
    m_split->clear();
    m_split->hide();
    m_splitCaption->hide();
    m_info = {};
    m_mappingSection->hide();
    showStatus("Reading the dataset's subsets and splits…");
    updateAction();
    QUrlQuery params;
    params.addQueryItem("repo", repo);
    QPointer<DatasetImportDialog> self(this);
    m_client->get("/datasets/hub/info?" + params.toString(QUrl::FullyEncoded), [self, repo](int status, const QJsonDocument &doc) {
        if (!self || self->m_repo != repo) return;
        if (status != 200 || !doc.isObject()) {
            const auto detail = doc.object().value("detail").toObject();
            self->showStatus(DatasetDownloads::errorText(status, doc), "error", detail.value("url").toString());
            self->refit();
            return;
        }
        int preferred = -1;
        {
            const QSignalBlocker block(self->m_split);
            for (const auto &value : doc.object().value("splits").toArray()) {
                const auto split = value.toObject();
                const auto config = split.value("config").toString(), name = split.value("split").toString();
                const double rows = split.value("rows").toDouble(), bytes = split.value("bytes").toDouble();
                QString label = (config == "default" ? QString() : config + " / ") + name;
                QStringList facts;
                if (rows > 0) facts << countOf(qint64(rows), "row");
                if (bytes > 0) facts << bytesText(bytes);
                if (!facts.isEmpty()) label += " — " + facts.join(" · ");
                self->m_split->addItem(label, QStringList{config, name, QString::number(qint64(rows))});
                if (preferred < 0 && name == "train") preferred = self->m_split->count() - 1;
            }
            self->m_split->setCurrentIndex(-1);
        }
        self->m_split->setVisible(self->m_split->count() > 0);
        self->m_splitCaption->setVisible(self->m_split->count() > 0);
        self->m_split->setCurrentIndex(qMax(0, preferred));   // fills the row cap and name, then previews
        self->showStatus({});
        self->refit();
    });
}

void DatasetImportDialog::schedulePreview() { m_previewTimer->start(); }

QJsonObject DatasetImportDialog::mapping() const {
    const auto kind = m_kind->currentData().toString();
    if (kind == "auto") return {};
    QJsonObject result{{"kind", kind}};
    if (kind == "prompt_response") {
        result["prompt"] = m_prompt->currentText();
        result["response"] = m_response->currentText();
        result["system"] = m_system->currentIndex() > 0 ? m_system->currentText() : QString();
    } else if (kind == "text") {
        result["text"] = m_text->currentText();
    } else {
        result["messages"] = m_messages->currentText();
    }
    return result;
}

void DatasetImportDialog::loadPreview() {
    if (!m_client || !m_client->isReady()) return;
    const int generation = ++m_previewGeneration;
    QPointer<DatasetImportDialog> self(this);
    auto done = [self, generation](int status, const QJsonDocument &doc) {
        if (!self || generation != self->m_previewGeneration) return;
        if (status != 200 || !doc.isObject()) {
            const auto detail = doc.object().value("detail").toObject();
            self->m_info = {};
            self->m_mappingSection->hide();
            self->showStatus(DatasetDownloads::errorText(status, doc), "error", detail.value("url").toString());
            self->updateAction();
            self->refit();
            return;
        }
        self->applyPreview(doc.object());
    };
    const auto map = m_mappingChosen ? mapping() : QJsonObject{};
    if (m_source == Source::File) {
        const auto path = m_path->text().trimmed();
        if (path.isEmpty()) return;
        QJsonObject body{{"path", path}};
        if (!map.isEmpty()) body["mapping"] = map;
        showStatus("Reading the file…");
        m_client->post("/datasets/inspect", body, done);
    } else if (m_source == Source::Hub) {
        const auto parts = m_split->currentData().toStringList();
        if (m_repo.isEmpty() || parts.size() < 2) return;
        QUrlQuery params;
        params.addQueryItem("repo", m_repo);
        params.addQueryItem("config", parts[0]);
        params.addQueryItem("split", parts[1]);
        for (auto it = map.begin(); it != map.end(); ++it)
            if (!it.value().toString().isEmpty()) params.addQueryItem(it.key(), it.value().toString());
        showStatus("Reading the first rows…");
        m_client->get("/datasets/hub/preview?" + params.toString(QUrl::FullyEncoded), done);
    }
}

void DatasetImportDialog::setColumns(const QStringList &columns) {
    if (columns == m_columns) return;
    m_columns = columns;
    for (auto *combo : {m_prompt, m_response, m_text, m_messages}) {
        const QSignalBlocker block(combo);
        combo->clear();
        combo->addItems(columns);
    }
    const QSignalBlocker block(m_system);
    m_system->clear();
    m_system->addItem("None");
    m_system->addItems(columns);
}

void DatasetImportDialog::setSuggested(const QJsonObject &suggested) {
    const auto select = [](ComboBox *combo, const QString &value) {
        const int index = combo->findText(value);
        if (index >= 0) combo->setCurrentIndex(index);
    };
    m_kind->setCurrentIndex(qMax(0, m_kind->findData(suggested.value("kind").toString("auto"))));
    select(m_prompt, suggested.value("prompt").toString());
    select(m_response, suggested.value("response").toString());
    if (!suggested.value("system").toString().isEmpty()) select(m_system, suggested.value("system").toString());
    else m_system->setCurrentIndex(0);
    select(m_text, suggested.value("text").toString());
    select(m_messages, suggested.value("messages").toString());
}

void DatasetImportDialog::applyPreview(const QJsonObject &info) {
    m_info = info;
    const bool plainText = info.value("format").toString() == "text";
    QStringList columns;
    for (const auto &value : info.value("columns").toArray()) columns << value.toString();
    setColumns(columns);
    const bool needsMapping = info.value("needs_mapping").toBool();
    if (!m_mappingChosen) {
        // A recognised file stays on Automatic; otherwise the suggested columns are filled in and previewed.
        setSuggested(needsMapping ? info.value("suggested").toObject() : QJsonObject{{"kind", "auto"}});
        if (needsMapping) {
            m_mappingChosen = true;
            updateMappingFields();
            loadPreview();
            return;
        }
    }
    QString detected;
    if (plainText) detected = "Plain text: each paragraph becomes one training sample.";
    else if (!needsMapping) detected = "Recognised automatically. Choose columns yourself to train on something else.";
    else detected = "These columns are not a format Magnite knows. Check the columns below before importing.";
    if (!columns.isEmpty() && !plainText) detected += "\nColumns: " + columns.join(", ");
    m_detected->setText(detected);
    const auto error = info.value("error").toString();
    const auto samples = info.value("samples").toArray();
    QString preview = samples.isEmpty() ? QStringLiteral("No samples to show yet.") : samplesText(samples);
    if (const int skipped = info.value("skipped").toInt())
        preview += skipped == 1 ? QStringLiteral("\n1 of the first rows has an empty field and will be left out.")
                                : QString("\n%1 of the first rows have an empty field and will be left out.").arg(skipped);
    m_preview->setText(preview);
    m_mappingSection->setVisible(true);
    for (auto *widget : m_mappingSection->findChildren<QWidget *>())
        if (widget->objectName() == "datasetMappingKind") widget->setEnabled(!plainText);
    updateMappingFields();
    if (!error.isEmpty()) showStatus(error, "error");
    else if (needsMapping && m_kind->currentData().toString() == "auto") showStatus("Choose which columns to train on.", "warn");
    else showStatus({});
    updateAction();
    refit();
}

void DatasetImportDialog::updateMappingFields() {
    const auto kind = m_kind->currentData().toString();
    const bool plainText = m_info.value("format").toString() == "text";
    const auto show = [this](QWidget *editor, bool visible) {
        editor->setVisible(visible);
        for (int i = 0; i < m_columnsGrid->count(); ++i) {
            auto *label = qobject_cast<QLabel *>(m_columnsGrid->itemAt(i)->widget());
            if (label && label->buddy() == editor) label->setVisible(visible);
        }
    };
    show(m_kind, !plainText);
    show(m_prompt, kind == "prompt_response");
    show(m_response, kind == "prompt_response");
    show(m_system, kind == "prompt_response");
    show(m_text, kind == "text");
    show(m_messages, kind == "messages");
    refit();
}

void DatasetImportDialog::updateAction() {
    bool ready = !m_busy;
    if (m_source == Source::Paste) ready = ready && !m_paste->toPlainText().trimmed().isEmpty();
    else ready = ready && !m_info.isEmpty() && m_info.value("error").toString().isEmpty()
                 && !m_info.value("samples").toArray().isEmpty();
    ready = ready && !m_name->text().trimmed().isEmpty();
    m_action->setEnabled(ready);
}

void DatasetImportDialog::setDefaultName(const QString &name) {
    if (!m_nameEdited) m_name->setText(name);
}

void DatasetImportDialog::showStatus(const QString &message, const QString &state, const QString &url) {
    m_status->setText(message);
    m_status->setProperty("state", state);
    m_status->style()->unpolish(m_status);
    m_status->style()->polish(m_status);
    m_status->setVisible(!message.isEmpty());
    m_statusUrl = url;
    m_statusLink->setVisible(!url.isEmpty());
}

void DatasetImportDialog::submit() {
    if (!m_client || !m_client->isReady() || m_busy) return;
    const auto name = m_name->text().trimmed();
    const auto map = m_kind->currentData().toString() == "auto" ? QJsonObject{} : mapping();
    QJsonObject body{{"name", name}};
    if (!map.isEmpty()) body["mapping"] = map;
    if (m_source != Source::Paste && m_limit->isChecked()) body["max_rows"] = m_maxRows->value();
    m_busy = true;
    updateAction();
    QPointer<DatasetImportDialog> self(this);
    if (m_source == Source::Hub) {
        const auto parts = m_split->currentData().toStringList();
        if (parts.size() < 2) { m_busy = false; updateAction(); return; }
        body["repo"] = m_repo;
        body["config"] = parts[0];
        body["split"] = parts[1];
        if (!m_downloads) { m_busy = false; showStatus("Downloads are not available here.", "error"); return; }
        showStatus("Starting the download…");
        m_downloads->start(body, [self](const QString &job, const QString &error) {
            if (!self) return;
            if (!error.isEmpty()) { self->m_busy = false; self->showStatus(error, "error"); self->updateAction(); return; }
            self->m_job = job;
            self->m_close->setText("Close");
            self->m_close->setToolTip("The download keeps running; the dataset appears in your list when it is ready");
            self->watchJob();
        });
        return;
    }
    if (m_link) {
        const QJsonObject link{{"path", m_path->text().trimmed()},
                               {"mapping", map.isEmpty() ? QJsonObject{{"kind", "auto"}} : map}};
        showStatus("Linking…");
        m_client->post("/storage/link", link, [self](int status, const QJsonDocument &doc) {
            if (!self) return;
            self->m_busy = false;
            if (status != 201 || !doc.isObject()) {
                self->showStatus("Could not link it: " + DatasetDownloads::errorText(status, doc), "error");
                self->updateAction();
                return;
            }
            emit self->imported(doc.object().value("id").toString(), doc.object().value("name").toString());
            self->accept();
        });
        return;
    }
    if (m_source == Source::File) {
        body["path"] = m_path->text().trimmed();
    } else {
        body["content"] = m_paste->toPlainText();
        body["format"] = m_pasteFormat->currentData().toString();
    }
    showStatus("Importing…");
    m_client->post("/datasets/ingest", body, [self](int status, const QJsonDocument &doc) {
        if (!self) return;
        self->m_busy = false;
        if (status != 201 || !doc.isObject()) {
            self->showStatus("Import failed: " + DatasetDownloads::errorText(status, doc), "error");
            self->updateAction();
            return;
        }
        const auto record = doc.object();
        emit self->imported(record.value("id").toString(), record.value("name").toString());
        self->accept();
    });
}

void DatasetImportDialog::watchJob() {
    if (m_job.isEmpty() || !m_downloads) return;
    const auto job = m_downloads->job(m_job);
    if (job.isEmpty()) return;
    const auto state = job.value("state").toString();
    m_progress->setVisible(DatasetDownloads::isActive(job));
    m_progress->setValue(DatasetDownloads::percent(job));
    if (DatasetDownloads::isActive(job)) {
        QString line = "Downloading " + m_repo + ": " + DatasetDownloads::progressText(job);
        showStatus(line + "\nYou can close this window; the download keeps going.");
        return;
    }
    m_busy = false;
    m_job.clear();
    if (state == "done") {
        const auto dataset = job.value("dataset").toObject();
        emit imported(dataset.value("id").toString(), dataset.value("name").toString());
        accept();
        return;
    }
    m_close->setText("Cancel");
    showStatus(DatasetDownloads::progressText(job), state == "cancelled" ? "warn" : "error", job.value("error_url").toString());
    updateAction();
}

void DatasetImportDialog::refit() {
    const auto *screen = this->screen();
    const int room = screen ? screen->availableGeometry().height() - 80 : 760;
    QTimer::singleShot(0, this, [this, room] { fitToContent(m_scroll, qMax(width(), 640), qMin(room, 820)); });
}
