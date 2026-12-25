#include "panels/adapterstab.h"

#include "backend_client.h"
#include "download_manager.h"
#include "panels/hubdetailpage.h"
#include "panels/hubui.h"
#include "panels/modelcard.h"
#include "widgets/button.h"
#include "widgets/listrow.h"
#include "widgets/uikit.h"

#include <QHBoxLayout>
#include <QJsonDocument>
#include <QPointer>
#include <QShowEvent>
#include <QUrlQuery>
#include <QVBoxLayout>

using namespace HubUi;

AdaptersTab::AdaptersTab(QWidget *parent) : QWidget(parent) {
    setObjectName("hubAdapters");
    m_body = new QVBoxLayout(this);
    m_body->setContentsMargins(0, 0, 0, 0);
    m_body->setSpacing(6);
}

QString AdaptersTab::unavailable(const QString &kind) {
    if (kind == "peft") return {};
    return kind == "pickle" ? QStringLiteral("Only safetensors adapters are supported")
                            : QStringLiteral("GGUF adapters are not supported yet");
}

QHash<QString, QString> AdaptersTab::installed(const QJsonArray &adapters) {
    QHash<QString, QString> found;
    for (const auto &value : adapters) {
        const auto adapter = value.toObject();
        const QString repo = adapter.value("meta").toObject().value("hub").toObject().value("repo").toString();
        if (!repo.isEmpty()) found.insert(repo.toLower(), adapter.value("id").toString());
    }
    return found;
}

void AdaptersTab::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (loaded() && !m_loading) refreshInstalled();
}

void AdaptersTab::refreshInstalled() {
    if (!m_client || !m_client->isReady()) return;
    m_client->get("/adapters", [guard = QPointer<AdaptersTab>(this)](int code, const QJsonDocument &document) {
        if (!guard || code != 200) return;
        const auto found = installed(document.array());
        for (auto &entry : guard->m_adapters) {
            const QString id = found.value(entry.value("repo_id").toString().toLower());
            entry["downloaded"] = !id.isEmpty();
            entry["adapter_id"] = id;
        }
        guard->updateActions();
    });
}

void AdaptersTab::setDownloadManager(DownloadManager *downloads) {
    m_downloads = downloads;
    if (!downloads) return;
    connect(downloads, &DownloadManager::changed, this, &AdaptersTab::updateActions);
    connect(downloads, &DownloadManager::finished, this, [this](const QString &repo, bool success) {
        if (!success) return;
        const auto *item = m_downloads->find(repo);
        const bool adapter = item && !item->adapterBase.isEmpty();
        // One GGUF file of the model is not enough: adapters need its original weights.
        if (item && !adapter && item->file.isEmpty() && repo.compare(m_state.value("base").toString(), Qt::CaseInsensitive) == 0) m_state["base_downloaded"] = true;
        for (auto &entry : m_adapters)
            if (adapter && entry.value("repo_id").toString().compare(repo, Qt::CaseInsensitive) == 0) entry["downloaded"] = true;
        updateActions();
        if (adapter) refreshInstalled();   // for its id
    });
}

void AdaptersTab::load(const QString &repo) {
    m_repo = repo;
    m_state = {};
    m_inRepository = {};
    m_adapters.clear();
    m_next = -1;
    fetch(0);
}

void AdaptersTab::fetch(int offset) {
    const auto generation = ++m_generation;
    m_error.clear();
    if (!m_client || !m_client->isReady()) {
        m_error = "The local service is not ready.";
        render();
        return;
    }
    m_loading = true;
    render();
    QUrlQuery query;
    query.addQueryItem("repo", m_repo);
    query.addQueryItem("offset", QString::number(offset));
    m_client->get("/adapters/hub?" + query.toString(QUrl::FullyEncoded),
                  [guard = QPointer<AdaptersTab>(this), generation, offset](int code, const QJsonDocument &document) {
        if (!guard || generation != guard->m_generation) return;
        guard->m_loading = false;
        const auto reply = document.object();
        if (code != 200) {
            guard->m_error = reply.value("detail").toString();
            if (guard->m_error.isEmpty()) guard->m_error = QString("Adapters could not be loaded (HTTP %1).").arg(code);
            guard->m_next = offset;   // Retry asks for the same page
            guard->render();
            return;
        }
        guard->m_state = reply;
        if (offset == 0) guard->m_inRepository = reply.value("in_repo").toArray();
        for (const auto &value : reply.value("adapters").toArray()) {
            const auto adapter = value.toObject();
            const auto id = adapter.value("repo_id").toString();
            const bool seen = std::any_of(guard->m_adapters.cbegin(), guard->m_adapters.cend(),
                                          [&id](const QJsonObject &entry) { return entry.value("repo_id").toString() == id; });
            if (!seen) guard->m_adapters << adapter;
        }
        guard->m_next = reply.value("next_offset").toInt(-1);
        guard->render();
    });
}

QWidget *AdaptersTab::row(const QJsonObject &adapter, bool inRepository, QWidget *parent) {
    const QString repo = adapter.value(inRepository ? "path" : "repo_id").toString();
    const QString kind = adapter.value("kind").toString();
    QFrame *frame = nullptr;
    if (inRepository) {
        frame = new QFrame(parent);
        frame->setObjectName("hubAdapterRow");
    } else {
        frame = new ListRow("hubAdapterRow", [this, repo] { emit openRepository(repo); }, parent);
    }
    frame->setProperty("repo", repo);
    frame->setAccessibleName(repo);
    UiKit::setRowDivider(frame);
    auto *line = new QHBoxLayout(frame);
    line->setContentsMargins(12, 10, 12, 10);
    line->setSpacing(10);
    auto *identity = new QVBoxLayout;
    identity->setSpacing(3);
    auto *top = new QHBoxLayout;
    top->setSpacing(8);
    auto *name = new HubElideLabel("hubModelName", frame);
    name->setFullText(repo.section('/', -1));
    name->setFitTip(repo);
    name->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    top->addWidget(name);
    top->addWidget(UiKit::tag("Adapter", "muted", frame), 0, Qt::AlignVCenter);
    top->addStretch(1);
    identity->addLayout(top);
    QStringList facts;
    if (!inRepository) facts << repo.section('/', 0, 0);
    facts << (kind == "gguf" ? "GGUF" : kind == "pickle" ? "PyTorch" : "Safetensors");
    if (adapter.value("size_bytes").toDouble() > 0) facts << ModelCard::formatBytes(qint64(adapter.value("size_bytes").toDouble()));
    if (!inRepository) facts << countLabel(adapter.value("downloads").toDouble()) + " downloads";
    if (adapter.value("gated").toBool()) facts << "access on request";
    auto *meta = new HubElideLabel("hubRowMeta", frame);
    meta->setFullText(facts.join(" · "));
    identity->addWidget(meta);
    line->addLayout(identity, 1);
    if (const QString reason = unavailable(kind); !reason.isEmpty()) {
        auto *why = label(reason, "hubSmallMeta", frame);
        why->setWordWrap(false);
        why->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        line->addWidget(why);
        return frame;
    }
    auto *action = new Button("Download", frame);
    action->setObjectName("hubAdapterAction");
    action->setProperty("repo", repo);
    connect(action, &QPushButton::clicked, this, [this, repo] {
        for (const auto &entry : m_adapters) {
            if (entry.value("repo_id").toString() != repo) continue;
            if (entry.value("downloaded").toBool()) emit openInLibrary(entry.value("adapter_id").toString());
            else emit downloadRequested(repo, entry.value("size_bytes"), m_state);
            return;
        }
    });
    line->addWidget(action);
    return frame;
}

void AdaptersTab::render() {
    while (auto *item = m_body->takeAt(0)) {
        if (auto *widget = item->widget()) { widget->hide(); widget->deleteLater(); }
        delete item;
    }
    const QString base = m_state.value("base").toString(m_repo);
    auto *title = label("Adapters for " + base.section('/', -1), "hubSectionTitle", this);
    title->setObjectName("hubAdaptersTitle");
    title->setToolTip(base);
    m_body->addWidget(title);
    auto *intro = label("Small add-ons that change this model. They need it to run.", "hubMeta", this);
    intro->setObjectName("hubAdaptersIntro");
    m_body->addWidget(intro);
    if (!m_inRepository.isEmpty()) {
        m_body->addWidget(label("In this repository", "hubSmallMeta", this));
        for (const auto &file : m_inRepository) m_body->addWidget(row(file.toObject(), true, this));
        if (!m_adapters.isEmpty()) m_body->addWidget(label("On Hugging Face", "hubSmallMeta", this));
    }
    for (const auto &adapter : m_adapters) m_body->addWidget(row(adapter, false, this));
    QString text;
    if (m_loading) text = "Finding adapters…";
    else if (!m_error.isEmpty()) text = m_error;
    else if (m_adapters.isEmpty())
        text = m_next >= 0 ? "None among the most downloaded results. Show more looks further."
                           : "No adapters for this model were found on the Hub.";
    if (!text.isEmpty()) {
        auto *note = label(text, "hubMeta", this);
        note->setObjectName("hubAdaptersNote");
        m_body->addWidget(note);
    }
    if (!m_loading && (!m_error.isEmpty() || m_next >= 0)) {
        const bool failed = !m_error.isEmpty();
        auto *button = new Button(failed ? "Retry" : "Show more", this);
        button->setObjectName(failed ? "hubAdaptersRetry" : "hubAdaptersMore");
        connect(button, &QPushButton::clicked, this, [this] { fetch(qMax(0, m_next)); });
        m_body->addWidget(button, 0, Qt::AlignLeft);
    }
    updateActions();
    // The page only shows once its tab is open: rows added to a visible page need showing themselves.
    for (int i = 0; i < m_body->count(); ++i) if (auto *widget = m_body->itemAt(i)->widget()) widget->show();
}

void AdaptersTab::updateActions() {
    for (auto *action : findChildren<QPushButton *>("hubAdapterAction")) {
        const QString repo = action->property("repo").toString();
        const auto entry = std::find_if(m_adapters.cbegin(), m_adapters.cend(),
                                        [&repo](const QJsonObject &adapter) { return adapter.value("repo_id").toString() == repo; });
        const bool local = entry != m_adapters.cend() && entry->value("downloaded").toBool();
        const auto *item = m_downloads && m_downloads->isPending(repo) ? m_downloads->find(repo) : nullptr;
        QString text = local ? "Downloaded" : "Download";
        if (item) text = item->state == DownloadManager::State::Queued ? QString("Queued") : QString("Downloading %1%").arg(qBound(0, int(item->progress), 100));
        action->setText(text);
        action->setEnabled(!item);
        action->setToolTip(local && !item ? "Open it in Library" : QString());
        action->setAccessibleName(text + " " + repo);
    }
}
