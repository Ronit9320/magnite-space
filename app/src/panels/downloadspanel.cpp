#include "panels/downloadspanel.h"
#include "textformat.h"

#include "dataset_downloads.h"
#include "download_manager.h"
#include "modelfacts.h"
#include "panels/modelcard.h"
#include "widgets/uikit.h"
#include "widgets/button.h"
#include "widgets/confirmation.h"
#include "widgets/edgescrollbar.h"
#include "widgets/emptystate.h"
#include "widgets/progressbar.h"
#include "theme.h"

#include <QUrl>
#include <QDesktopServices>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QScrollArea>
#include <QShowEvent>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace {
using State = DownloadManager::State;

QLabel *label(const QString &text, const QString &name, QWidget *parent) {
    auto *widget = new QLabel(text, parent);
    widget->setObjectName(name);
    widget->setWordWrap(true);
    widget->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return widget;
}

QVBoxLayout *section(QWidget *parent, QVBoxLayout *page, const QString &title, QHBoxLayout **header = nullptr) {
    // DL1: a bordered card: a small-caps heading, a divider, then the rows split by dividers.
    auto *frame = new QFrame(parent);
    frame->setObjectName("hubSurface");
    frame->setProperty("downloadCard", true);
    auto *body = new QVBoxLayout(frame);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    auto *top = new QHBoxLayout;
    top->setContentsMargins(16, 10, 16, 10);
    top->setSpacing(10);
    auto *heading = label(title, "hubSectionTitle", frame);
    UiKit::makeEyebrow(heading);
    heading->setTextInteractionFlags(Qt::NoTextInteraction);
    top->addWidget(heading, 1);
    body->addLayout(top);
    body->addWidget(UiKit::hairline(Qt::Horizontal, frame));
    if (header) *header = top;
    auto *rows = new QVBoxLayout;
    rows->setContentsMargins(16, 0, 16, 0);
    rows->setSpacing(0);
    body->addLayout(rows);
    page->addWidget(frame);
    return rows;
}

void clear(QLayout *layout) {
    while (auto *item = layout->takeAt(0)) {
        if (auto *child = item->layout()) clear(child);
        if (auto *widget = item->widget()) { widget->hide(); widget->deleteLater(); }
        delete item;
    }
}

QString pillName(State state) {
    switch (state) {
    case State::Done: return "hubLocalPill";
    case State::Failed:
    case State::Cancelled: return "downloadErrorPill";
    default: return "downloadActivePill";
    }
}

QString when(const QDateTime &time) {
    if (!time.isValid()) return {};
    const QDateTime now = QDateTime::currentDateTime();
    if (time.date() == now.date()) return "Today " + displayClock(time);
    if (time.date() == now.date().addDays(-1)) return "Yesterday " + displayClock(time);
    return displayDate(time, true);
}

// DL3: the sub-line under a pending download: "publisher · 1.2 of 2.0 GB · 4.1 MB/s", or why it waits.
QString subLine(const DownloadManager::Item &item) {
    QStringList parts;
    if (!item.adapterBase.isEmpty()) parts << "Adapter for " + item.adapterBase.section('/', -1);
    const QString who = item.repo.contains('/') ? item.repo.section('/', 0, 0) : QString();
    if (!who.isEmpty()) parts << who;
    if (item.state == State::Queued) {
        if (item.bytesTotal > 0) parts << ModelCard::formatBytes(item.bytesTotal);
        parts << "starts after the current download";
        return parts.join(" · ");
    }
    if (item.state == State::Starting) { parts << "starting…"; return parts.join(" · "); }
    if (item.state == State::Cancelling) { parts << "cancelling and removing partial files…"; return parts.join(" · "); }
    if (item.bytesTotal > 0) parts << ModelCard::formatBytes(item.bytesDone) + " of " + ModelCard::formatBytes(item.bytesTotal);
    else parts << QString("%1%").arg(qBound(0, int(item.progress), 100));
    const QString rate = DownloadManager::formatRate(item.bytesPerSecond);
    if (!rate.isEmpty()) parts << rate;
    QString line = parts.join(" · ");
    if (item.message.startsWith("Connection") || item.message.startsWith("Resuming")) line += "\n" + item.message;
    return line;
}

QFrame *row(QWidget *parent, bool first) {
    auto *frame = new QFrame(parent);
    frame->setObjectName("downloadRow");
    frame->setProperty("first", first);
    return frame;
}

Button *rowButton(const QString &text, QWidget *parent, const QString &name = {}) {
    auto *button = new Button(text, parent);
    if (!name.isEmpty()) button->setObjectName(name);
    button->setAutoDefault(false);
    return button;
}

// The × that takes a row out of History.
Button *removeButton(const QString &name, QWidget *parent, std::function<void()> remove) {
    auto *button = rowButton({}, parent, "downloadRemove");
    button->setProperty("themeIcon", "x");
    button->setProperty("themeIconSize", 14);
    button->setIcon(Theme::coloredIcon("x", QColor(Theme::textMuted()), 14));
    button->setIconSize(QSize(14, 14));
    button->setFlat(true);
    button->setToolTip("Remove from history");
    button->setAccessibleName(name);
    QObject::connect(button, &QPushButton::clicked, parent, std::move(remove));
    return button;
}

// DL6: "Llama-3.2-1B-Instruct · Q4_K_M": the repository's own name, the variant when one file was asked for.
QString shortTitle(const QString &repo, const QString &file) {
    const QString name = repo.contains('/') ? repo.section('/', 1) : repo;
    const QString variant = file.isEmpty() ? QString() : ModelFacts::quantLabel(file).isEmpty() ? file.section('/', -1) : ModelFacts::quantLabel(file);
    return variant.isEmpty() ? name : name + " · " + variant;
}
QString publisher(const QString &repo) { return repo.contains('/') ? repo.section('/', 0, 0) : QString(); }

// One download (DL3): a box tile, the title and a sub-line ("publisher · …"), an optional bar under them,
// the time at the right of the text, then the actions. With no bar (`centred`) the time lines up with the actions;
// over a bar it sits on the title's line.
struct RowParts { QFrame *frame; QLabel *title; QLabel *sub; QLabel *time; QHBoxLayout *actions; QVBoxLayout *text; };
RowParts downloadRow(QWidget *parent, bool first, const QString &repo, const QString &title, const QString &sub, const QString &time, bool centred,
                     const QString &icon = QStringLiteral("box")) {
    RowParts parts{};
    parts.frame = row(parent, first);
    parts.frame->setProperty("repo", repo);
    auto *line = new QHBoxLayout(parts.frame);
    line->setContentsMargins(0, 12, 0, 12);
    line->setSpacing(12);
    auto *tile = new QLabel(parts.frame);
    tile->setObjectName("downloadTile");
    tile->setFixedSize(34, 34);
    tile->setAlignment(Qt::AlignCenter);
    tile->setProperty("themeIcon", icon);
    tile->setProperty("themeIconSize", 16);
    tile->setPixmap(Theme::coloredIcon(icon, QColor(Theme::textSecondary()), 16).pixmap(16, 16));
    line->addWidget(tile, 0, Qt::AlignTop);
    parts.text = new QVBoxLayout;
    parts.text->setSpacing(3);
    auto *top = new QHBoxLayout;
    top->setSpacing(10);
    parts.title = label(title, "hubValue", parts.frame);
    parts.title->setWordWrap(false);
    parts.title->setToolTip(repo);
    top->addWidget(parts.title, 1);
    parts.time = label(time, "downloadTime", parts.frame);
    parts.time->setWordWrap(false);
    parts.time->setVisible(!time.isEmpty());
    if (!centred) top->addWidget(parts.time, 0, Qt::AlignTop);
    parts.text->addLayout(top);
    parts.sub = label(sub, "hubSmallMeta", parts.frame);
    parts.text->addWidget(parts.sub);
    line->addLayout(parts.text, 1);
    if (centred) line->addWidget(parts.time, 0, Qt::AlignVCenter);
    parts.actions = new QHBoxLayout;
    parts.actions->setSpacing(8);
    line->addLayout(parts.actions);
    return parts;
}

// Datasets: "alpaca · train", then "Dataset · tatsu-lab · 3.1 MB of 24 MB".
QString datasetTitle(const QJsonObject &job) {
    const QString config = job.value("config").toString(), split = job.value("split").toString();
    const QString part = config.isEmpty() || config == "default" ? split : config + " / " + split;
    return shortTitle(job.value("repo").toString(), {}) + (part.isEmpty() ? QString() : " · " + part);
}
QString datasetSub(const QJsonObject &job, const QString &detail) {
    QStringList parts{"Dataset"};
    if (const QString who = publisher(job.value("repo").toString()); !who.isEmpty()) parts << who;
    if (!detail.isEmpty()) parts << detail;
    return parts.join(" · ");
}
QString datasetKey(const QJsonObject &job) { return "dataset:" + job.value("id").toString(); }
}  // namespace

DownloadsPanel::DownloadsPanel(DownloadManager *downloads, QWidget *parent)
    : BasePanel("Downloads", parent, true), m_downloads(downloads) {
    setObjectName("downloadsPanel");
    // DL1: a centred column (at most 760px) of group cards.
    auto *body = new QWidget(this);
    auto *centre = new QHBoxLayout(body);
    centre->setContentsMargins(0, 0, 10, 24);
    centre->addStretch(1);
    auto *column = new QWidget(body);
    column->setObjectName("downloadsColumn");
    column->setMaximumWidth(760);
    column->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    centre->addWidget(column, 100);
    centre->addStretch(1);
    auto *page = new QVBoxLayout(column);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(14);
    body = column;

    // DL4: with nothing in any group, one page-level empty state instead of empty cards.
    m_empty = new EmptyState("download", "No downloads yet", "Models and datasets you download from Discover show their progress here.", body);
    m_empty->setObjectName("downloadsEmpty");
    page->addWidget(m_empty);
    auto *browse = rowButton("Find models", body, {});
    browse->setObjectName("downloadsBrowse");
    browse->setToolTip("Open the Model hub");
    connect(browse, &QPushButton::clicked, this, &DownloadsPanel::browseRequested);
    page->addWidget(browse, 0, Qt::AlignHCenter);
    m_browse = browse;

    m_pending = section(body, page, "In progress");
    m_pending->parentWidget()->setProperty("downloadGroup", "progress");

    m_queued = section(body, page, "Queued");
    m_queuedCard = m_queued->parentWidget();      // hidden while nothing waits
    m_queuedCard->setProperty("downloadGroup", "queued");

    m_partials = section(body, page, "Unfinished");
    m_partialCard = m_partials->parentWidget();   // the section card; hidden while there are none
    m_partialCard->setProperty("downloadGroup", "unfinished");

    m_history = section(body, page, "History");
    m_history->parentWidget()->setProperty("downloadGroup", "history");
    m_clearHistory = rowButton("Clear history", this, {});
    connect(m_clearHistory, &QPushButton::clicked, this, [this] {
        if (Ui::confirmRemoval(this, "Clear download history?",
                               "This removes the list of finished, failed and cancelled downloads.\n\nDownloaded models, datasets and partial files are not affected.")) {
            m_downloads->clearHistory();
            if (m_datasets) m_datasets->clearHistory();
        }
    });
    page->addStretch();

    // Window header, as in Settings: title and summary, a close button, and a drag region.
    auto *heading = new QHBoxLayout;
    heading->setContentsMargins(34, 26, 24, 0);
    auto *copy = new QVBoxLayout;
    copy->setSpacing(8);
    auto *title = label("Downloads", "settingsTitle", this);
    m_title = title;
    title->setTextInteractionFlags(Qt::NoTextInteraction);
    title->setProperty("windowDragRegion", true);
    copy->addWidget(title);
    m_summary = label({}, "panelSubtitle", this);
    m_summary->setProperty("windowDragRegion", true);
    copy->addWidget(m_summary);
    heading->addLayout(copy, 1);
    heading->addWidget(m_clearHistory, 0, Qt::AlignTop);   // the Models header takes it in the app (headerAction())
    auto *close = new Button("×", this);
    m_close = close;
    close->setObjectName("settingsClose");
    close->setAccessibleName("Close downloads");
    close->setFixedSize(30, 30);
    connect(close, &QPushButton::clicked, this, &DownloadsPanel::closeRequested);
    heading->addWidget(close, 0, Qt::AlignTop);
    contentLayout()->addLayout(heading);
    contentLayout()->addSpacing(20);

    auto *scroll = new QScrollArea(this);
    scroll->setObjectName("cardScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->viewport()->setAutoFillBackground(false);
    scroll->setWidget(body->parentWidget());
    EdgeScrollBar::attach(scroll);
    auto *scrollRow = new QHBoxLayout;
    scrollRow->setContentsMargins(34, 0, 14, 0);
    scrollRow->addWidget(scroll, 1);
    contentLayout()->addLayout(scrollRow, 1);

    connect(m_downloads, &DownloadManager::changed, this, [this] {
        if (structure() != m_structure) rebuild();
        else updateLive();
    });
    connect(m_downloads, &DownloadManager::partialsChanged, this, [this] { renderPartials(); });
    rebuild();
}

void DownloadsPanel::setDatasetDownloads(DatasetDownloads *datasets) {
    if (m_datasets) disconnect(m_datasets, nullptr, this, nullptr);
    m_datasets = datasets;
    if (datasets)
        connect(datasets, &DatasetDownloads::changed, this, [this] {
            if (structure() != m_structure) rebuild();
            else updateLive();
        });
    rebuild();
}

QWidget *DownloadsPanel::headerAction() const { return m_clearHistory; }

void DownloadsPanel::useAsTab() {
    // In Models › Downloads the tab names the page and nothing closes it.
    m_title->hide();
    m_close->hide();
    m_summary->hide();   // DL2: no subtitle; the Models header names the page
}

void DownloadsPanel::showEvent(QShowEvent *event) {
    BasePanel::showEvent(event);
    m_downloads->refreshPartials();
    if (m_datasets) m_datasets->importEarlier();
}

QString DownloadsPanel::structure() const {
    QStringList parts;
    for (const auto &item : m_downloads->pending()) parts << item.repo + ":" + QString::number(int(item.state));
    parts << "|";
    for (const auto &item : m_downloads->history())
        parts << item.repo + ":" + QString::number(int(item.state)) + ":" + item.finished.toString(Qt::ISODate);
    if (m_datasets) {
        parts << "|";
        for (const auto &job : m_datasets->jobs())
            if (DatasetDownloads::isActive(job)) parts << job.value("id").toString();
        parts << "|";
        for (const auto &job : m_datasets->history())
            parts << job.value("id").toString() + ":" + job.value("finished").toString() + ":" + QString::number(job.value("tried").toInt());
    }
    return parts.join(",");
}

void DownloadsPanel::rebuild() {
    m_structure = structure();
    renderPending();
    renderPartials();
    renderHistory();
    updateEmpty();
}

void DownloadsPanel::updateEmpty() {
    bool any = false;
    for (auto *card : {m_pending->parentWidget(), m_queuedCard, m_partialCard, m_history->parentWidget()}) any |= card && !card->isHidden();
    m_empty->setVisible(!any);
    m_browse->setVisible(!any);
}

void DownloadsPanel::renderPending() {
    clear(m_pending);
    clear(m_queued);
    m_live.clear();
    const auto items = m_downloads->pending();
    const int queued = std::count_if(items.begin(), items.end(), [](const auto &item) { return item.state == State::Queued; });
    QString summary = "Track, queue and manage downloads.";
    const int datasets = m_datasets ? m_datasets->activeCount() : 0;
    const int running = items.size() - queued + datasets;
    if (running || queued)
        summary = (running ? QString("%1 downloading").arg(running) : QString()) +
                  (running && queued ? ", " : "") + (queued ? QString("%1 queued").arg(queued) : QString()) + ".";
    m_summary->setText(summary);
    m_queuedCard->setVisible(queued > 0);
    m_pending->parentWidget()->setVisible(running > 0);   // DL4: an empty group is hidden
    bool firstRunning = true, firstQueued = true;
    for (const auto &item : items) {
        const bool waiting = item.state == State::Queued;
        QVBoxLayout *group = waiting ? m_queued : m_pending;
        QWidget *host = group->parentWidget();
        const bool frontOfQueue = waiting && firstQueued;
        auto parts = downloadRow(host, waiting ? firstQueued : firstRunning, item.repo, shortTitle(item.repo, item.file), {},
                                 waiting ? (frontOfQueue ? QStringLiteral("Next") : QString()) : DownloadManager::formatEta(item), waiting);
        (waiting ? firstQueued : firstRunning) = false;
        auto *pill = new QLabel(DownloadManager::stateLabel(item.state), parts.frame);   // read by screen readers with the row
        pill->setObjectName(pillName(item.state));
        pill->hide();
        if (waiting && !frontOfQueue) {
            auto *next = rowButton("Download next", parts.frame, {});
            next->setAccessibleName("Download " + item.repo + " next");
            connect(next, &QPushButton::clicked, this, [this, repo = item.repo] { m_downloads->downloadNext(repo); });
            parts.actions->addWidget(next);
        }
        auto *cancel = rowButton(item.state == State::Queued ? "Remove" : "Cancel", parts.frame);
        cancel->setEnabled(item.state != State::Cancelling);
        cancel->setAccessibleName((item.state == State::Queued ? "Remove from queue " : "Cancel download ") + item.repo);
        connect(cancel, &QPushButton::clicked, this, [this, repo = item.repo] { m_downloads->cancel(repo); });
        parts.actions->addWidget(cancel);
        LiveRow live;
        if (item.state != State::Queued) {
            auto *bar = new ProgressBar(parts.frame);
            bar->setRange(0, 100);
            bar->setTextVisible(false);
            bar->setFixedHeight(4);
            bar->setValue(qBound(0, int(item.progress), 100));
            bar->setAccessibleName("Download progress for " + item.repo);
            parts.text->addSpacing(4);
            parts.text->addWidget(bar);
            live.bar = bar;
        }
        live.status = parts.sub;
        live.time = parts.time;
        live.pill = pill;
        live.cancel = cancel;
        parts.sub->setText(subLine(item));
        m_live.insert(item.repo, live);
        group->addWidget(parts.frame);
    }
    if (!datasets) return;
    for (const auto &job : m_datasets->jobs()) {
        if (!DatasetDownloads::isActive(job)) continue;
        const QString repo = job.value("repo").toString();
        auto parts = downloadRow(m_pending->parentWidget(), firstRunning, repo, datasetTitle(job),
                                 datasetSub(job, DatasetDownloads::progressText(job)), {}, false, "database");
        firstRunning = false;
        parts.frame->setProperty("dataset", true);
        auto *cancel = rowButton("Cancel", parts.frame);
        cancel->setAccessibleName("Cancel dataset download " + repo);
        connect(cancel, &QPushButton::clicked, this, [this, cancel, id = job.value("id").toString()] {
            cancel->setEnabled(false);
            if (m_datasets) m_datasets->cancel(id);
        });
        parts.actions->addWidget(cancel);
        auto *bar = new ProgressBar(parts.frame);
        bar->setRange(0, 100);
        bar->setTextVisible(false);
        bar->setFixedHeight(4);
        bar->setValue(DatasetDownloads::percent(job));
        bar->setAccessibleName("Download progress for " + repo);
        parts.text->addSpacing(4);
        parts.text->addWidget(bar);
        LiveRow live;
        live.status = parts.sub;
        live.bar = bar;
        m_live.insert(datasetKey(job), live);
        m_pending->addWidget(parts.frame);
    }
}

void DownloadsPanel::updateLive() {
    for (const auto &item : m_downloads->pending()) {
        const auto it = m_live.constFind(item.repo);
        if (it == m_live.cend()) continue;
        if (it->status) it->status->setText(subLine(item));
        if (it->time && item.state != State::Queued) { it->time->setText(DownloadManager::formatEta(item)); it->time->setVisible(!it->time->text().isEmpty()); }
        if (it->bar) it->bar->setValue(qBound(0, int(item.progress), 100));
        if (it->pill) it->pill->setText(DownloadManager::stateLabel(item.state));
        if (it->cancel) it->cancel->setEnabled(item.state != State::Cancelling);
    }
    if (!m_datasets) return;
    for (const auto &job : m_datasets->jobs()) {
        const auto it = m_live.constFind(datasetKey(job));
        if (it == m_live.cend()) continue;
        if (it->status) it->status->setText(datasetSub(job, DatasetDownloads::progressText(job)));
        if (it->bar) it->bar->setValue(DatasetDownloads::percent(job));
    }
}

void DownloadsPanel::renderPartials() {
    clear(m_partials);
    QWidget *host = m_partials->parentWidget();
    QList<QJsonObject> partials;
    for (const auto &partial : m_downloads->partials())
        if (!m_downloads->isPending(partial.value("repo").toString())) partials << partial;
    if (m_partialCard) m_partialCard->setVisible(!partials.isEmpty());
    bool first = true;
    for (const auto &partial : partials) {
        const QString repo = partial.value("repo").toString();
        const auto modified = QDateTime::fromString(partial.value("modified").toString(), Qt::ISODate).toLocalTime();
        QStringList sub;
        if (!publisher(repo).isEmpty()) sub << publisher(repo);
        sub << ModelCard::formatBytes(qint64(partial.value("bytes").toDouble())) + " already downloaded";
        auto parts = downloadRow(host, first, repo, shortTitle(repo, {}), sub.join(" · "), when(modified), true);
        first = false;
        auto *resume = rowButton("Resume", parts.frame);
        resume->setAccessibleName("Resume download " + repo);
        connect(resume, &QPushButton::clicked, this, [this, repo] { m_downloads->enqueue(repo); });
        parts.actions->addWidget(resume);
        auto *remove = rowButton("Delete partial files", parts.frame);
        remove->setAccessibleName("Delete partial files of " + repo);
        connect(remove, &QPushButton::clicked, this, [this, repo] {
            if (Ui::confirmRemoval(this, "Delete partial files?",
                                   QString("Delete the unfinished download of “%1”?\n\nA later download starts from the beginning.").arg(repo)))
                m_downloads->deletePartial(repo);
        });
        parts.actions->addWidget(remove);
        m_partials->addWidget(parts.frame);
    }
    updateEmpty();
}

void DownloadsPanel::renderHistory() {
    clear(m_history);
    QWidget *host = m_history->parentWidget();
    const auto &items = m_downloads->history();
    QList<QJsonObject> datasets = m_datasets ? m_datasets->history() : QList<QJsonObject>{};
    const bool any = !items.isEmpty() || !datasets.isEmpty();
    m_clearHistory->setVisible(any);
    host->setVisible(any);   // DL4
    bool first = true;
    // Both lists run newest first; the datasets that finished after `time` come before it.
    const auto datasetsAfter = [&](const QDateTime &time) {
        while (!datasets.isEmpty() && (!time.isValid() || QDateTime::fromString(datasets.first().value("finished").toString(), Qt::ISODate) >= time)) {
            addDatasetHistory(datasets.takeFirst(), first);
            first = false;
        }
    };
    for (const auto &item : items) {
        if (item.finished.isValid()) datasetsAfter(item.finished);
        const bool done = item.state == State::Done;
        QStringList sub;
        if (!item.adapterBase.isEmpty()) sub << "Adapter for " + item.adapterBase.section('/', -1);
        if (!publisher(item.repo).isEmpty()) sub << publisher(item.repo);
        if (item.bytesTotal > 0) sub << ModelCard::formatBytes(done ? item.bytesTotal : item.bytesDone) +
                                          (done ? QString() : " of " + ModelCard::formatBytes(item.bytesTotal));
        if (!done && !item.message.isEmpty()) sub << item.message;   // DL6: the reason beside "Failed"
        auto parts = downloadRow(host, first, item.repo, shortTitle(item.repo, item.file), sub.join(" · "), done ? when(item.finished) : QString(), true);
        first = false;
        if (!done) {
            // DL6: "Failed" (or "Cancelled") in the error tone where the time would be; the time moves to the tooltip.
            parts.time->setText(DownloadManager::stateLabel(item.state));
            parts.time->setObjectName("downloadErrorPill");
            parts.time->setToolTip(when(item.finished));
            parts.time->show();
        }
        if (!done && !m_downloads->isPending(item.repo)) {
            const auto fix = DownloadManager::failureAction(item);
            if (!fix.label.isEmpty()) {
                auto *action = rowButton(fix.label, parts.frame);
                action->setProperty("failureAction", true);
                action->setAccessibleName(fix.label + " for " + item.repo);
                connect(action, &QPushButton::clicked, this, [this, fix] {
                    if (fix.signIn) emit signInRequested();
                    else QDesktopServices::openUrl(QUrl(fix.url));
                });
                parts.actions->addWidget(action);
            }
            auto *retry = rowButton("Retry", parts.frame);
            retry->setAccessibleName("Retry download " + item.repo);
            connect(retry, &QPushButton::clicked, this, [this, repo = item.repo] { m_downloads->retry(repo); });
            parts.actions->addWidget(retry);
        }
        if (done) {
            auto *open = rowButton("Open", parts.frame, {});
            open->setAccessibleName("Open " + item.repo);
            open->setToolTip("The model's page in Discover");
            connect(open, &QPushButton::clicked, this, [this, repo = item.repo] { emit openRepository(repo); });
            parts.actions->addWidget(open);
        }
        parts.actions->addWidget(removeButton("Remove " + item.repo + " from history", parts.frame,
                                              [this, repo = item.repo] { m_downloads->removeFromHistory(repo); }));
        m_history->addWidget(parts.frame);
    }
    datasetsAfter({});
    updateEmpty();
}

void DownloadsPanel::addDatasetHistory(const QJsonObject &job, bool first) {
    const QString id = job.value("id").toString(), repo = job.value("repo").toString(), state = job.value("state").toString();
    const bool done = state == "done";
    const auto dataset = job.value("dataset").toObject();
    const QString finished = when(QDateTime::fromString(job.value("finished").toString(), Qt::ISODate).toLocalTime());
    auto parts = downloadRow(m_history->parentWidget(), first, repo, datasetTitle(job),
                             datasetSub(job, done ? countOf(dataset.value("rows").toInt(), "row") : job.value("error").toString()),
                             done ? finished : QString(), true, "database");
    parts.frame->setProperty("dataset", true);
    if (!done) {
        parts.time->setText(DownloadManager::stateLabel(state == "cancelled" ? State::Cancelled : State::Failed));
        parts.time->setObjectName("downloadErrorPill");
        parts.time->setToolTip(finished);
        parts.time->show();
        const auto jobs = m_datasets->jobs();
        const bool running = std::any_of(jobs.begin(), jobs.end(), [&job](const QJsonObject &other) {
            return DatasetDownloads::isActive(other) && datasetTitle(other) == datasetTitle(job) && other.value("repo") == job.value("repo");
        });
        if (job.value("request").isObject() && !running) {
            auto *retry = rowButton("Retry", parts.frame);
            retry->setAccessibleName("Retry dataset download " + repo);
            connect(retry, &QPushButton::clicked, this, [this, retry, id] {
                retry->setEnabled(false);
                if (m_datasets) m_datasets->retry(id);
            });
            parts.actions->addWidget(retry);
        }
    } else {
        auto *open = rowButton("Open", parts.frame, {});
        open->setAccessibleName("Open dataset " + repo);
        open->setToolTip("The dataset in your Library");
        connect(open, &QPushButton::clicked, this, [this, dataset] { emit openDataset(dataset.value("id").toString()); });
        parts.actions->addWidget(open);
    }
    parts.actions->addWidget(removeButton("Remove dataset " + repo + " from history", parts.frame,
                                          [this, id] { if (m_datasets) m_datasets->removeFromHistory(id); }));
    m_history->addWidget(parts.frame);
}
