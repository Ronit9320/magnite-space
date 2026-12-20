#include "panels/downloadspanel.h"
#include "textformat.h"

#include "download_manager.h"
#include "modelfacts.h"
#include "panels/modelcard.h"
#include "widgets/uikit.h"
#include "widgets/button.h"
#include "widgets/confirmation.h"
#include "widgets/edgescrollbar.h"
#include "widgets/progressbar.h"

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
    auto *frame = new QFrame(parent);
    frame->setObjectName("hubSurface");
    auto *body = new QVBoxLayout(frame);
    body->setContentsMargins(22, 21, 22, 21);
    body->setSpacing(12);
    auto *top = new QHBoxLayout;
    top->setSpacing(10);
    auto *heading = label(title, "hubSectionTitle", frame);
    UiKit::makeEyebrow(heading);
    heading->setTextInteractionFlags(Qt::NoTextInteraction);
    top->addWidget(heading, 1);
    body->addLayout(top);
    if (header) *header = top;
    auto *rows = new QVBoxLayout;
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

QString progressLine(const DownloadManager::Item &item) {
    if (item.state == State::Queued) return "Waiting for the current download to finish.";
    if (item.state == State::Starting) return "Starting…";
    if (item.state == State::Cancelling) return "Cancelling and removing partial files…";
    QStringList parts;
    parts << QString("%1%").arg(qBound(0, int(item.progress), 100));
    if (item.bytesTotal > 0) parts << ModelCard::formatBytes(item.bytesDone) + " of " + ModelCard::formatBytes(item.bytesTotal);
    else if (item.bytesDone > 0) parts << ModelCard::formatBytes(item.bytesDone);
    const QString rate = DownloadManager::formatRate(item.bytesPerSecond);
    if (!rate.isEmpty()) parts << rate;
    const QString eta = DownloadManager::formatEta(item);
    if (!eta.isEmpty()) parts << eta;
    QString line = parts.join("  ·  ");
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
}  // namespace

DownloadsPanel::DownloadsPanel(DownloadManager *downloads, QWidget *parent)
    : BasePanel("Downloads", parent, true), m_downloads(downloads) {
    setObjectName("downloadsPanel");
    auto *body = new QWidget(this);
    auto *page = new QVBoxLayout(body);
    page->setContentsMargins(0, 0, 10, 24);
    page->setSpacing(18);

    QHBoxLayout *activeHeader = nullptr;
    m_pending = section(body, page, "In progress", &activeHeader);
    m_pending->parentWidget()->setProperty("downloadGroup", "progress");
    auto *browse = rowButton("Find models", body, {});
    browse->setToolTip("Open the Model hub");
    connect(browse, &QPushButton::clicked, this, &DownloadsPanel::browseRequested);
    activeHeader->addWidget(browse);

    m_queued = section(body, page, "Queued");
    m_queuedCard = m_queued->parentWidget();      // hidden while nothing waits
    m_queuedCard->setProperty("downloadGroup", "queued");

    m_partials = section(body, page, "Unfinished");
    m_partialCard = m_partials->parentWidget();   // the section card; hidden while there are none
    m_partialCard->setProperty("downloadGroup", "unfinished");

    QHBoxLayout *historyHeader = nullptr;
    m_history = section(body, page, "History", &historyHeader);
    m_history->parentWidget()->setProperty("downloadGroup", "history");
    m_clearHistory = rowButton("Clear history", body, {});
    connect(m_clearHistory, &QPushButton::clicked, this, [this] {
        if (Ui::confirmRemoval(this, "Clear download history?",
                               "This removes the list of finished, failed and cancelled downloads.\n\nDownloaded models and partial files are not affected."))
            m_downloads->clearHistory();
    });
    historyHeader->addWidget(m_clearHistory);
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
    scroll->setWidget(body);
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

QWidget *DownloadsPanel::headerAction() const { return m_clearHistory; }

void DownloadsPanel::useAsTab() {
    // In Models › Downloads the tab names the page and nothing closes it.
    m_title->hide();
    m_close->hide();
}

void DownloadsPanel::showEvent(QShowEvent *event) {
    BasePanel::showEvent(event);
    m_downloads->refreshPartials();
}

QString DownloadsPanel::structure() const {
    QStringList parts;
    for (const auto &item : m_downloads->pending()) parts << item.repo + ":" + QString::number(int(item.state));
    parts << "|";
    for (const auto &item : m_downloads->history())
        parts << item.repo + ":" + QString::number(int(item.state)) + ":" + item.finished.toString(Qt::ISODate);
    return parts.join(",");
}

void DownloadsPanel::rebuild() {
    m_structure = structure();
    renderPending();
    renderPartials();
    renderHistory();
}

void DownloadsPanel::renderPending() {
    clear(m_pending);
    clear(m_queued);
    m_live.clear();
    const auto items = m_downloads->pending();
    const int queued = std::count_if(items.begin(), items.end(), [](const auto &item) { return item.state == State::Queued; });
    QString summary = "Track, queue and manage model downloads.";
    const int running = items.size() - queued;
    if (!items.isEmpty())
        summary = (running ? QString("%1 downloading").arg(running) : QString()) +
                  (running && queued ? ", " : "") + (queued ? QString("%1 queued").arg(queued) : QString()) + ".";
    m_summary->setText(summary);
    m_queuedCard->setVisible(queued > 0);
    if (running == 0) {
        auto *empty = label(queued ? "Nothing is downloading. The queue starts when the local service is ready."
                                   : "Nothing is downloading. Choose a model in Discover and it will appear here.", "hubMeta", m_pending->parentWidget());
        m_pending->addWidget(empty);
    }
    bool firstRunning = true, firstQueued = true;
    for (const auto &item : items) {
        const bool waiting = item.state == State::Queued;
        QVBoxLayout *group = waiting ? m_queued : m_pending;
        QWidget *host = group->parentWidget();
        auto *frame = row(host, waiting ? firstQueued : firstRunning);
        const bool frontOfQueue = waiting && firstQueued;
        (waiting ? firstQueued : firstRunning) = false;
        auto *layout = new QVBoxLayout(frame);
        layout->setContentsMargins(0, 12, 0, 12);
        layout->setSpacing(8);
        auto *top = new QHBoxLayout;
        top->setSpacing(10);
        const QString variant = item.file.isEmpty() ? QString() : ModelFacts::quantLabel(item.file).isEmpty() ? item.file.section('/', -1) : ModelFacts::quantLabel(item.file);
        auto *name = label(variant.isEmpty() ? item.repo : item.repo + " · " + variant, "hubValue", frame);
        top->addWidget(name, 1);
        auto *pill = new QLabel(DownloadManager::stateLabel(item.state), frame);
        pill->setObjectName(pillName(item.state));
        pill->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        top->addWidget(pill, 0, Qt::AlignVCenter);
        auto *open = rowButton("Model page", frame, {});
        connect(open, &QPushButton::clicked, this, [this, repo = item.repo] { emit openRepository(repo); });
        top->addWidget(open);
        if (waiting && !frontOfQueue) {
            auto *next = rowButton("Download next", frame, {});
            next->setAccessibleName("Download " + item.repo + " next");
            connect(next, &QPushButton::clicked, this, [this, repo = item.repo] { m_downloads->downloadNext(repo); });
            top->addWidget(next);
        }
        auto *cancel = rowButton(item.state == State::Queued ? "Remove" : "Cancel", frame);
        cancel->setEnabled(item.state != State::Cancelling);
        cancel->setAccessibleName((item.state == State::Queued ? "Remove from queue " : "Cancel download ") + item.repo);
        connect(cancel, &QPushButton::clicked, this, [this, repo = item.repo] { m_downloads->cancel(repo); });
        top->addWidget(cancel);
        layout->addLayout(top);
        LiveRow live;
        if (item.state != State::Queued) {
            auto *bar = new ProgressBar(frame);
            bar->setRange(0, 100);
            bar->setTextVisible(false);
            bar->setFixedHeight(5);
            bar->setValue(qBound(0, int(item.progress), 100));
            bar->setAccessibleName("Download progress for " + item.repo);
            layout->addWidget(bar);
            live.bar = bar;
        }
        auto *status = label(progressLine(item), "hubSmallMeta", frame);
        layout->addWidget(status);
        live.status = status;
        live.pill = pill;
        live.cancel = cancel;
        m_live.insert(item.repo, live);
        group->addWidget(frame);
    }
}

void DownloadsPanel::updateLive() {
    for (const auto &item : m_downloads->pending()) {
        const auto it = m_live.constFind(item.repo);
        if (it == m_live.cend()) continue;
        if (it->status) it->status->setText(progressLine(item));
        if (it->bar) it->bar->setValue(qBound(0, int(item.progress), 100));
        if (it->pill) it->pill->setText(DownloadManager::stateLabel(item.state));
        if (it->cancel) it->cancel->setEnabled(item.state != State::Cancelling);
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
        auto *frame = row(host, first);
        first = false;
        auto *layout = new QHBoxLayout(frame);
        layout->setContentsMargins(0, 12, 0, 12);
        layout->setSpacing(10);
        auto *text = new QVBoxLayout;
        text->setSpacing(4);
        text->addWidget(label(repo, "hubValue", frame));
        const auto modified = QDateTime::fromString(partial.value("modified").toString(), Qt::ISODate).toLocalTime();
        text->addWidget(label(QString("%1 already downloaded · stopped %2")
                                  .arg(ModelCard::formatBytes(qint64(partial.value("bytes").toDouble())), when(modified)),
                              "hubSmallMeta", frame));
        layout->addLayout(text, 1);
        auto *resume = rowButton("Resume", frame, "primaryBtn");
        resume->setAccessibleName("Resume download " + repo);
        connect(resume, &QPushButton::clicked, this, [this, repo] { m_downloads->enqueue(repo); });
        layout->addWidget(resume);
        auto *remove = rowButton("Delete files", frame, "destructiveBtn");
        remove->setAccessibleName("Delete partial files of " + repo);
        connect(remove, &QPushButton::clicked, this, [this, repo] {
            if (Ui::confirmRemoval(this, "Delete partial files?",
                                   QString("Delete the unfinished download of “%1”?\n\nA later download starts from the beginning.").arg(repo)))
                m_downloads->deletePartial(repo);
        });
        layout->addWidget(remove);
        m_partials->addWidget(frame);
    }
}

void DownloadsPanel::renderHistory() {
    clear(m_history);
    QWidget *host = m_history->parentWidget();
    const auto &items = m_downloads->history();
    m_clearHistory->setVisible(!items.isEmpty());
    if (items.isEmpty()) {
        m_history->addWidget(label("Finished, failed and cancelled downloads are listed here.", "hubMeta", host));
        return;
    }
    bool first = true;
    for (const auto &item : items) {
        auto *frame = row(host, first);
        first = false;
        auto *layout = new QVBoxLayout(frame);
        layout->setContentsMargins(0, 12, 0, 12);
        layout->setSpacing(6);
        auto *top = new QHBoxLayout;
        top->setSpacing(10);
        top->addWidget(label(item.repo, "hubValue", frame), 1);
        auto *pill = new QLabel(DownloadManager::stateLabel(item.state), frame);
        pill->setObjectName(pillName(item.state));
        pill->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        top->addWidget(pill, 0, Qt::AlignVCenter);
        if (item.state != State::Done && !m_downloads->isPending(item.repo)) {
            const auto fix = DownloadManager::failureAction(item);
            if (!fix.label.isEmpty()) {
                auto *action = rowButton(fix.label, frame, "primaryBtn");
                action->setProperty("failureAction", true);   // keeps primaryBtn styling
                action->setAccessibleName(fix.label + " for " + item.repo);
                connect(action, &QPushButton::clicked, this, [this, fix] {
                    if (fix.signIn) emit signInRequested();
                    else QDesktopServices::openUrl(QUrl(fix.url));
                });
                top->addWidget(action);
            }
            auto *retry = rowButton("Retry", frame);
            retry->setAccessibleName("Retry download " + item.repo);
            connect(retry, &QPushButton::clicked, this, [this, repo = item.repo] { m_downloads->retry(repo); });
            top->addWidget(retry);
        }
        auto *open = rowButton("Model page", frame, {});
        connect(open, &QPushButton::clicked, this, [this, repo = item.repo] { emit openRepository(repo); });
        top->addWidget(open);
        auto *remove = rowButton("Remove", frame, {});
        remove->setAccessibleName("Remove " + item.repo + " from history");
        connect(remove, &QPushButton::clicked, this, [this, repo = item.repo] { m_downloads->removeFromHistory(repo); });
        top->addWidget(remove);
        layout->addLayout(top);
        QStringList meta;
        if (item.finished.isValid()) meta << when(item.finished);
        if (item.bytesTotal > 0) meta << ModelCard::formatBytes(item.state == State::Done ? item.bytesTotal : item.bytesDone) +
                                             (item.state == State::Done ? QString() : " of " + ModelCard::formatBytes(item.bytesTotal));
        if (!meta.isEmpty()) layout->addWidget(label(meta.join("  ·  "), "hubSmallMeta", frame));
        if (item.state != State::Done && !item.message.isEmpty()) {
            auto *detail = label(item.message, "statusLabel", frame);
            detail->setProperty("state", "error");
            layout->addWidget(detail);
        }
        m_history->addWidget(frame);
    }
}
