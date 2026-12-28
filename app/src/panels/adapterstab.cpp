#include "panels/adapterstab.h"

#include "backend_client.h"
#include "download_manager.h"
#include "panels/adapterdialogs.h"
#include "panels/hubdetailpage.h"
#include "panels/hubui.h"
#include "panels/modelcard.h"
#include "widgets/button.h"
#include "widgets/listrow.h"
#include "widgets/uikit.h"

#include <QHBoxLayout>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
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

QString AdaptersTab::unavailable(const QString &kind, const QJsonArray &files) {
    if (kind == "peft" || !files.isEmpty()) return {};
    return kind == "pickle" ? QStringLiteral("Only safetensors adapters are supported")
                            : QStringLiteral("No adapter file was found");
}

QString AdaptersTab::installedKey(const QString &repo, const QString &file) {
    return repo.toLower() + '\n' + file;
}

QHash<QString, QString> AdaptersTab::installed(const QJsonArray &adapters) {
    QHash<QString, QString> found;
    for (const auto &value : adapters) {
        const auto adapter = value.toObject();
        const auto hub = adapter.value("meta").toObject().value("hub").toObject();
        const QString repo = hub.value("repo").toString();
        if (!repo.isEmpty()) found.insert(installedKey(repo, hub.value("file").toString()), adapter.value("id").toString());
    }
    return found;
}

QJsonArray AdaptersTab::markFiles(const QJsonArray &files, const QString &repo, const QHash<QString, QString> &installed) {
    QJsonArray marked;
    for (const auto &value : files) {
        auto file = value.toObject();
        const QString id = installed.value(installedKey(repo, file.value("path").toString()));
        file["downloaded"] = !id.isEmpty();
        file["adapter_id"] = id;
        marked.append(file);
    }
    return marked;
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
            const QString repo = entry.value("repo_id").toString(), id = found.value(installedKey(repo));
            entry["downloaded"] = !id.isEmpty();
            entry["adapter_id"] = id;
            entry["files"] = markFiles(entry.value("files").toArray(), repo, found);
        }
        guard->m_inRepository = markFiles(guard->m_inRepository, guard->m_repo, found);
        guard->updateActions();
    });
}

void AdaptersTab::refreshBase() {
    if (m_state.isEmpty() || !m_client || !m_client->isReady()) return;
    QUrlQuery query;
    query.addQueryItem("repo", m_repo);
    query.addQueryItem("limit", "1");
    m_client->get("/adapters/hub?" + query.toString(QUrl::FullyEncoded),
                  [guard = QPointer<AdaptersTab>(this), repo = m_repo](int code, const QJsonDocument &document) {
        if (!guard || code != 200 || guard->m_repo != repo || guard->m_state.isEmpty()) return;
        const auto reply = document.object();
        for (const QString key : {"base_downloaded", "base_bytes", "base_gguf", "base_gguf_converts"}) guard->m_state[key] = reply.value(key);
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
        if (item && !adapter) refreshBase();
        // One GGUF file is not its original weights; whether adapters run on that file is for the service to say.
        if (item && !adapter && item->file.isEmpty() && repo.compare(m_state.value("base").toString(), Qt::CaseInsensitive) == 0) m_state["base_downloaded"] = true;
        if (adapter && item->file.isEmpty())
            for (auto &entry : m_adapters)
                if (entry.value("repo_id").toString().compare(repo, Qt::CaseInsensitive) == 0) entry["downloaded"] = true;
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
    const auto files = inRepository ? QJsonArray{adapter} : adapter.value("files").toArray();
    QStringList formats;
    if (kind != "gguf") formats << (kind == "pickle" ? "PyTorch" : "Safetensors");
    if (!files.isEmpty()) formats << (files.size() > 1 ? QString("%1 GGUF files").arg(files.size()) : QString("GGUF"));
    facts << formats.join(", ");
    if (kind == "gguf" && !inRepository && files.size() == 1 && files.first().toObject().value("size_bytes").toDouble() > 0)
        facts << ModelCard::formatBytes(qint64(files.first().toObject().value("size_bytes").toDouble()));
    if (adapter.value("size_bytes").toDouble() > 0) facts << ModelCard::formatBytes(qint64(adapter.value("size_bytes").toDouble()));
    if (!inRepository) facts << countLabel(adapter.value("downloads").toDouble()) + " downloads";
    if (adapter.value("gated").toBool()) facts << "access on request";
    auto *meta = new HubElideLabel("hubRowMeta", frame);
    meta->setFullText(facts.join(" · "));
    identity->addWidget(meta);
    line->addLayout(identity, 1);
    if (const QString reason = unavailable(kind, files); !reason.isEmpty()) {
        auto *why = label(reason, "hubSmallMeta", frame);
        why->setWordWrap(false);
        why->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        line->addWidget(why);
        return frame;
    }
    if (inRepository) line->addWidget(action(m_repo, true, repo, frame));
    else {
        if (!files.isEmpty()) line->addWidget(action(repo, true, files.size() == 1 ? files.first().toObject().value("path").toString() : QString(), frame));
        if (kind == "peft") line->addWidget(action(repo, false, {}, frame));
    }
    return frame;
}

// A row's button: the standard adapter's, one GGUF file's, or (no file) the choice between several.
QPushButton *AdaptersTab::action(const QString &repo, bool gguf, const QString &file, QWidget *row) {
    auto *button = new Button("Download", row);
    button->setObjectName(gguf ? "hubGgufAction" : "hubAdapterAction");
    button->setProperty("repo", repo);
    button->setProperty("file", file);
    connect(button, &QPushButton::clicked, this, [this, repo, gguf, file] { act(repo, gguf, file); });
    return button;
}

QJsonArray AdaptersTab::filesOf(const QString &repo, const QString &file) const {
    QJsonArray all;
    if (repo == m_repo) all = m_inRepository;
    for (const auto &entry : m_adapters)
        if (entry.value("repo_id").toString() == repo) all = entry.value("files").toArray();
    if (file.isEmpty()) return all;
    for (const auto &value : all) if (value.toObject().value("path").toString() == file) return {value};
    return {};
}

void AdaptersTab::act(const QString &repo, bool gguf, const QString &file) {
    if (!gguf) {
        for (const auto &entry : m_adapters) {
            if (entry.value("repo_id").toString() != repo) continue;
            if (entry.value("downloaded").toBool()) emit openInLibrary(entry.value("adapter_id").toString());
            else emit downloadRequested(repo, {}, entry.value("size_bytes"), m_state);
            return;
        }
        return;
    }
    // The page may be rebuilt while the choice is open: the dialog belongs to the window, not to this tab.
    const QPointer<AdaptersTab> guard(this);
    const QString path = file.isEmpty() ? AdapterDialogs::chooseFile(window(), repo, filesOf(repo, {})) : file;
    if (!guard || path.isEmpty()) return;
    const auto found = filesOf(repo, path);
    if (found.isEmpty()) return;
    const auto entry = found.first().toObject();
    if (entry.value("downloaded").toBool()) emit openInLibrary(entry.value("adapter_id").toString());
    else emit downloadRequested(repo, path, entry.value("size_bytes"), m_state);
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
    const auto buttons = findChildren<QPushButton *>(QRegularExpression("^hub(Adapter|Gguf)Action$"));
    for (auto *button : buttons) {
        const QString repo = button->property("repo").toString(), file = button->property("file").toString();
        const bool gguf = button->objectName() == "hubGgufAction";
        const auto entry = std::find_if(m_adapters.cbegin(), m_adapters.cend(),
                                        [&repo](const QJsonObject &adapter) { return adapter.value("repo_id").toString() == repo; });
        const auto files = gguf ? filesOf(repo, file) : QJsonArray();
        const bool several = gguf && file.isEmpty();
        const bool local = gguf ? !several && !files.isEmpty() && files.first().toObject().value("downloaded").toBool()
                                : entry != m_adapters.cend() && entry->value("downloaded").toBool();
        // The row has two buttons when the repository holds both formats: say which one is GGUF.
        const bool both = gguf && entry != m_adapters.cend() && entry->value("kind").toString() == "peft";
        const auto *item = m_downloads && m_downloads->isPending(repo) ? m_downloads->find(repo) : nullptr;
        const bool mine = item && (gguf ? !item->file.isEmpty() && !item->adapterBase.isEmpty() && (several || item->file == file)
                                        : item->file.isEmpty() && !item->adapterBase.isEmpty());
        QString text = several ? QString(both ? "GGUF files…" : "Choose file…")
                     : local ? QString(both ? "GGUF downloaded" : "Downloaded") : QString(both ? "Download GGUF" : "Download");
        if (mine) text = item->state == DownloadManager::State::Queued ? QString("Queued") : QString("Downloading %1%").arg(qBound(0, int(item->progress), 100));
        button->setText(text);
        button->setEnabled(!item || (local && !mine));
        button->setToolTip(mine ? QString() : local ? "Open it in Library" : item ? "Another file of this repository is downloading" : file);
        button->setAccessibleName(text + " " + (file.isEmpty() ? repo : file));
    }
}
