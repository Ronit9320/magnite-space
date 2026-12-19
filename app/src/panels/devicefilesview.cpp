#include "panels/devicefilesview.h"

#include "backend_client.h"
#include "linkedlabel.h"
#include "widgets/button.h"
#include "widgets/confirmation.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

namespace {
QLabel *text(const QString &value, const char *name, QWidget *parent) {
    auto *label = new QLabel(value, parent);
    label->setObjectName(name);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    return label;
}
QPushButton *action(const QString &value, const char *name, QWidget *parent) {
    auto *button = new Button(value, parent);
    button->setObjectName(name);
    return button;
}
QString bytesText(qint64 bytes) {
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}
qint64 bytesOf(const QJsonObject &row) { return row.value("bytes").toVariant().toLongLong(); }
void clear(QVBoxLayout *rows) {
    while (auto *item = rows->takeAt(0)) {
        if (auto *widget = item->widget()) widget->deleteLater();
        delete item;
    }
}
QString query(std::initializer_list<std::pair<QString, QString>> items) {
    QUrlQuery q;
    for (const auto &[key, value] : items) q.addQueryItem(key, QString::fromUtf8(QUrl::toPercentEncoding(value)));
    return q.toString(QUrl::FullyEncoded);
}
constexpr int kFoldAfter = 5;   // rows a section shows before "Show all"
const QHash<QString, QString> kLeftoverKinds = {
    {"unfinished", "Unfinished download"}, {"no_weights", "Details only, no model weights"},
    {"unused_file", "File no model uses"}, {"original_weights", "Duplicate original/ weights"},
    {"unfinished_dataset", "Unfinished dataset download"}};
}  // namespace

DeviceFilesView::DeviceFilesView(BackendClient *client, QWidget *parent) : QWidget(parent), m_client(client) {
    setObjectName("deviceFiles");
    auto *body = new QVBoxLayout(this);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(14);

    // Overview: what the last scan found, and the two ways to start one.
    auto *overview = new QFrame(this);
    overview->setObjectName("deviceFilesOverview");
    auto *overviewBody = new QVBoxLayout(overview);
    overviewBody->setContentsMargins(18, 16, 18, 18);
    overviewBody->setSpacing(14);
    auto *header = new QHBoxLayout;
    header->setSpacing(10);
    m_summary = text("Connect to the local service to look for models and datasets on this computer.",
                     "settingsHint", overview);
    header->addWidget(m_summary, 1);
    m_scan = action("Scan now", "secondaryBtn", overview);
    m_scan->setAccessibleName("Scan this computer for models and datasets");
    m_addFolder = action("Scan folder…", "secondaryBtn", overview);
    header->addWidget(m_scan, 0, Qt::AlignVCenter);
    header->addWidget(m_addFolder, 0, Qt::AlignVCenter);
    overviewBody->addLayout(header);
    auto *metrics = new QHBoxLayout;
    metrics->setSpacing(10);
    metrics->addWidget(metric("linked", "Linked from other folders"), 1);
    metrics->addWidget(metric("leftovers", "Leftovers you can delete"), 1);
    metrics->addWidget(metric("places", "Places scanned"), 1);
    overviewBody->addLayout(metrics);
    body->addWidget(overview);
    connect(m_scan, &QPushButton::clicked, this, [this] { scan(true); });
    connect(m_addFolder, &QPushButton::clicked, this, &DeviceFilesView::addFolder);

    body->addWidget(section("leftovers", "Leftovers",
                            "Hugging Face cache files no model in your library needs. Deleting them frees space; "
                            "nothing you use is affected."));
    m_deleteAll = action("Delete all…", "destructiveBtn", this);
    if (auto *title = m_sections["leftovers"]->findChild<QHBoxLayout *>("deviceFilesSectionHeader"))
        title->addWidget(m_deleteAll, 0, Qt::AlignVCenter);
    connect(m_deleteAll, &QPushButton::clicked, this, [this] {
        qint64 total = 0;
        for (const auto &row : m_results.value("leftovers").toArray()) total += bytesOf(row.toObject());
        deleteLeftovers({}, total, QString("all %1 leftovers").arg(m_results.value("leftovers").toArray().size()));
    });
    body->addWidget(section("needs", "Needs setup",
                            "Datasets whose columns were not recognised. Set one up to choose what to train on."));
    body->addWidget(section("linked", "Linked from other folders",
                            "Used where they are, never copied. Removing one from a library keeps its file."));
    body->addWidget(section("places", "Places scanned",
                            "Where the scan looks. Add your own with Scan folder…; hover a place for its path."));
    body->addWidget(section("other", "Other data", "Data other tools keep on this computer."));
    body->addWidget(section("ignored", "Removed from your library",
                            "Scans skip these. Restore one to link it again."));

    m_poll = new QTimer(this);
    m_poll->setInterval(1000);
    connect(m_poll, &QTimer::timeout, this, &DeviceFilesView::refresh);
}

QWidget *DeviceFilesView::metric(const QString &name, const QString &caption) {
    auto *tile = new QFrame(this);
    tile->setObjectName("settingsMetric");
    auto *layout = new QVBoxLayout(tile);
    layout->setContentsMargins(14, 10, 14, 12);
    layout->setSpacing(2);
    auto *value = text("–", "settingsMetricValue", tile);
    layout->addWidget(value);
    layout->addWidget(text(caption, "settingsHint", tile));
    m_metrics.insert(name, value);
    return tile;
}

QWidget *DeviceFilesView::section(const QString &name, const QString &title, const QString &about) {
    auto *host = new QFrame(this);
    host->setObjectName("deviceFilesSection");
    auto *layout = new QVBoxLayout(host);
    layout->setContentsMargins(18, 14, 18, 8);
    layout->setSpacing(4);
    auto *head = new QHBoxLayout;
    head->setObjectName("deviceFilesSectionHeader");
    head->setSpacing(10);
    auto *heading = text(title, "settingsRowTitle", host);
    heading->setWordWrap(false);   // a section title stays on one line beside its count
    head->addWidget(heading);
    auto *count = text("", "deviceFilesCount", host);
    count->setWordWrap(false);
    head->addWidget(count);
    head->addStretch(1);
    layout->addLayout(head);
    layout->addWidget(text(about, "settingsHint", host));
    layout->addSpacing(4);
    auto *rows = new QVBoxLayout;
    rows->setSpacing(0);
    layout->addLayout(rows);
    auto *more = action("", "deviceFilesShowAll", host);
    more->setFlat(true);
    more->hide();
    connect(more, &QPushButton::clicked, this, [this, name] {
        if (m_expanded.contains(name)) m_expanded.remove(name); else m_expanded.insert(name);
        setResults(m_results);
    });
    layout->addWidget(more, 0, Qt::AlignLeft);
    host->hide();
    m_sections.insert(name, host);
    m_rows.insert(name, rows);
    m_counts.insert(name, count);
    m_showAll.insert(name, more);
    m_order << name;
    return host;
}

QWidget *DeviceFilesView::rowWidget(const QString &title, const QString &facts, const QString &size,
                                    const QString &tooltip, QWidget *parent) {
    auto *host = new QWidget(parent);
    host->setObjectName("deviceFilesRow");
    host->setToolTip(tooltip);
    auto *outer = new QVBoxLayout(host);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto *rule = new QFrame(host);
    rule->setObjectName("settingsRule");
    rule->setFixedHeight(1);
    outer->addWidget(rule);
    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 9, 0, 9);
    row->setSpacing(12);
    auto *copy = new QVBoxLayout;
    copy->setSpacing(2);
    auto *name = text(title, "settingsRowTitle", host);
    name->setTextInteractionFlags(Qt::TextSelectableByMouse);
    copy->addWidget(name);
    if (!facts.isEmpty()) copy->addWidget(text(facts, "deviceFilesFacts", host));
    row->addLayout(copy, 1);
    if (!size.isEmpty()) {
        auto *bytes = text(size, "deviceFilesSize", host);
        bytes->setWordWrap(false);
        bytes->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        row->addWidget(bytes, 0, Qt::AlignVCenter);
    }
    outer->addLayout(row);
    return host;
}

void DeviceFilesView::finishSection(const QString &name, int count, const QString &countText) {
    auto *rows = m_rows[name];
    const bool expanded = m_expanded.contains(name);
    for (int i = 0; i < rows->count(); ++i)
        if (auto *row = rows->itemAt(i)->widget()) {
            row->setVisible(expanded || i < kFoldAfter);
            if (i == 0)   // the first row needs no rule above it
                if (auto *rule = row->findChild<QFrame *>("settingsRule")) rule->hide();
        }
    auto *more = m_showAll[name];
    more->setVisible(count > kFoldAfter);
    more->setText(expanded ? QString("Show fewer") : QString("Show all (%1)").arg(count));
    m_counts[name]->setText(countText);
    m_sections[name]->setVisible(count > 0);
}

QPushButton *DeviceFilesView::removeFolderButton(const QString &path) const {
    for (auto *button : findChildren<QPushButton *>())
        if (button->accessibleName() == "Stop scanning " + path) return button;
    return nullptr;
}

QPushButton *DeviceFilesView::deleteFileButton(const QString &id) const {
    for (auto *button : findChildren<QPushButton *>())
        if (button->property("deleteFileId").toString() == id && !button->property("deleteFileId").isNull()) return button;
    return nullptr;
}

QString DeviceFilesView::deleteFileMessage(const QJsonObject &item) const {
    const QString name = item.value("name").toString(), path = item.value("path").toString();
    if (item.value("place").toString() == "hf_datasets")
        return QString("Delete “%1” from this computer?\n\nThis deletes the whole downloaded dataset, every split, from "
                       "the Hugging Face datasets cache, and removes its splits from your datasets. It cannot be undone.")
            .arg(name.section(" · ", 0, 0));
    return QString("Delete “%1” from this computer?\n\nThis deletes %2 and removes it from your library. "
                   "It cannot be undone.").arg(name, Linked::shortPath(path));
}

bool DeviceFilesView::sectionShown(const QString &name) const {
    auto *section = m_sections.value(name);
    return section && !section->isHidden();
}

QString DeviceFilesView::summaryText() const { return m_summary->text(); }

void DeviceFilesView::refresh() {
    if (!m_client || !m_client->isReady()) return;
    QPointer<DeviceFilesView> self(this);
    m_client->get("/storage/scan", [self](int status, const QJsonDocument &doc) {
        if (!self) return;
        if (status != 200 || !doc.isObject()) {
            self->m_poll->stop();
            self->m_summary->setText(QString("Could not read the scan results (HTTP %1).").arg(status));
            return;
        }
        const bool wasRunning = self->m_results.value("running").toBool();
        self->setResults(doc.object());
        if (wasRunning && !self->m_results.value("running").toBool()) emit self->librariesChanged();
    });
}

void DeviceFilesView::setResults(const QJsonObject &results) {
    m_results = results;
    const bool running = results.value("running").toBool();
    if (running && !m_poll->isActive()) m_poll->start();
    if (!running) m_poll->stop();
    m_scan->setEnabled(!running && !m_busy);
    m_addFolder->setEnabled(!running && !m_busy);

    const auto linked = results.value("linked").toArray();
    const auto leftovers = results.value("leftovers").toArray();
    const auto places = results.value("places").toArray();
    qint64 leftoverBytes = 0;
    for (const auto &row : leftovers) leftoverBytes += bytesOf(row.toObject());
    QStringList when;
    for (const auto &value : results.value("last_scan").toObject()) {
        const auto at = QDateTime::fromString(value.toString(), Qt::ISODate);
        if (at.isValid()) when << value.toString();
    }
    std::sort(when.begin(), when.end());
    QString summary = running ? QString("Scanning…") : when.isEmpty() ? QString("Not scanned yet.")
        : "Last scanned " + QLocale().toString(QDateTime::fromString(when.last(), Qt::ISODate).toLocalTime(),
                                               QLocale::ShortFormat) + ".";
    summary += QString(" %1 item%2 linked from other folders").arg(linked.size()).arg(linked.size() == 1 ? "" : "s");
    summary += leftovers.isEmpty() ? "." : QString("; %1 of leftovers can be deleted.").arg(bytesText(leftoverBytes));
    m_summary->setText(summary);
    m_metrics["linked"]->setText(QString::number(linked.size()));
    m_metrics["leftovers"]->setText(leftovers.isEmpty() ? QString("None") : bytesText(leftoverBytes));
    m_metrics["places"]->setText(QString::number(places.size()));

    QHash<QString, QString> placeLabels;
    QSet<QString> readOnly;
    for (const auto &value : places) {
        const auto place = value.toObject();
        const QString key = place.value("key").toString();
        placeLabels.insert(key, key.startsWith("user:") ? Linked::shortPath(place.value("path").toString())
                                                        : place.value("label").toString());
        if (place.value("read_only").toBool()) readOnly << key;
    }
    // "in …" names a known place, or the folder's own name (a user folder; a place this scan did not list).
    auto placeOf = [&](const QString &key, const QString &path = {}) {
        if (key.startsWith("user:")) return QFileInfo(key.mid(5)).fileName();
        if (placeLabels.contains(key)) return placeLabels.value(key);
        return path.isEmpty() ? QString("another folder") : QFileInfo(path).dir().dirName();
    };

    // Leftovers
    auto *rows = m_rows["leftovers"];
    clear(rows);
    for (const auto &value : leftovers) {
        const auto item = value.toObject();
        const QString id = item.value("id").toString(), label = item.value("label").toString();
        const QString repo = item.value("repo").toString();
        const qint64 bytes = bytesOf(item);
        auto *row = rowWidget(repo.isEmpty() ? label : repo, kLeftoverKinds.value(item.value("kind").toString()), bytesText(bytes),
                              item.value("path").toString(), m_sections["leftovers"]);
        auto *remove = action("Delete", "destructiveBtn", row);
        remove->setAccessibleName("Delete " + label);
        remove->setEnabled(!running && !m_busy);
        connect(remove, &QPushButton::clicked, this, [this, id, bytes, label] { deleteLeftovers(id, bytes, label); });
        row->findChild<QHBoxLayout *>()->addWidget(remove);
        rows->addWidget(row);
    }
    m_deleteAll->setVisible(leftovers.size() > 1);
    m_deleteAll->setEnabled(!running && !m_busy);
    m_deleteAll->setText(QString("Delete all (%1)…").arg(bytesText(leftoverBytes)));
    finishSection("leftovers", leftovers.size(), QString("%1 · %2").arg(leftovers.size()).arg(bytesText(leftoverBytes)));

    // Needs setup
    rows = m_rows["needs"];
    clear(rows);
    const auto needs = results.value("needs_setup").toArray();
    for (const auto &value : needs) {
        const auto item = value.toObject();
        const QString path = item.value("path").toString();
        auto *row = rowWidget(QFileInfo(path).fileName(), "In " + placeOf(item.value("place").toString(), path),
                              bytesText(bytesOf(item)), path, m_sections["needs"]);
        auto *setup = action("Set up…", "secondaryBtn", row);
        setup->setAccessibleName("Set up " + path);
        connect(setup, &QPushButton::clicked, this, [this, path] { emit setupRequested(path); });
        row->findChild<QHBoxLayout *>()->addWidget(setup);
        rows->addWidget(row);
    }
    finishSection("needs", needs.size(), QString::number(needs.size()));

    // Linked from other folders
    rows = m_rows["linked"];
    clear(rows);
    static const QHash<QString, QString> kinds = {{"model", "Model"}, {"adapter", "Adapter"}, {"dataset", "Dataset"}};
    for (const auto &value : linked) {
        const auto item = value.toObject();
        const QString id = item.value("id").toString(), place = item.value("place").toString();
        QStringList facts{kinds.value(item.value("kind").toString()), "in " + placeOf(place, item.value("path").toString())};
        if (item.value("missing").toBool()) facts << "missing";
        auto *row = rowWidget(item.value("name").toString(), facts.join(" · "), {}, item.value("path").toString(),
                              m_sections["linked"]);
        if (!readOnly.contains(place) && place != "hf_hub" && !item.value("missing").toBool()) {
            auto *remove = action("Delete file…", "destructiveBtn", row);
            remove->setProperty("deleteFileId", id);
            remove->setAccessibleName("Delete the file of " + item.value("name").toString());
            remove->setEnabled(!running && !m_busy);
            connect(remove, &QPushButton::clicked, this, [this, item] { deleteFile(item); });
            row->findChild<QHBoxLayout *>()->addWidget(remove);
        }
        rows->addWidget(row);
    }
    finishSection("linked", linked.size(), QString::number(linked.size()));

    // Places
    rows = m_rows["places"];
    clear(rows);
    for (const auto &value : places) {
        const auto place = value.toObject();
        const QString key = place.value("key").toString(), path = place.value("path").toString();
        QStringList facts;
        if (place.value("linked").toInt()) facts << QString("%1 linked").arg(place.value("linked").toInt());
        if (place.value("read_only").toBool()) facts << "read only";
        if (results.value("limit_hit").toArray().contains(key)) facts << "too large to scan fully";
        if (key.startsWith("user:")) facts.prepend("Added by you");
        auto *row = rowWidget(placeLabels.value(key), facts.join(" · "), bytesText(bytesOf(place)), path,
                              m_sections["places"]);
        if (key.startsWith("user:")) {
            auto *remove = action("Remove", "secondaryBtn", row);
            remove->setAccessibleName("Stop scanning " + path);
            int links = 0;
            for (const auto &item : linked)
                if (item.toObject().value("place").toString() == key) ++links;
            connect(remove, &QPushButton::clicked, this, [this, path, links] { removeFolder(path, links); });
            row->findChild<QHBoxLayout *>()->addWidget(remove);
        }
        rows->addWidget(row);
    }
    finishSection("places", places.size(), QString::number(places.size()));

    // Other data
    rows = m_rows["other"];
    clear(rows);
    const auto other = results.value("other").toArray();
    for (const auto &value : other) {
        const auto item = value.toObject();
        const QString id = item.value("id").toString(), label = item.value("label").toString(),
                      path = item.value("path").toString();
        auto *row = rowWidget(label, {}, bytesText(bytesOf(item)), path, m_sections["other"]);
        auto *show = action("Show in folder", "secondaryBtn", row);
        connect(show, &QPushButton::clicked, this, [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });
        row->findChild<QHBoxLayout *>()->addWidget(show);
        if (item.value("deletable").toBool()) {
            auto *remove = action("Delete…", "destructiveBtn", row);
            remove->setAccessibleName("Delete " + label);
            const qint64 bytes = bytesOf(item);
            connect(remove, &QPushButton::clicked, this, [this, id, label, bytes] { deleteOther(id, label, bytes); });
            row->findChild<QHBoxLayout *>()->addWidget(remove);
        }
        rows->addWidget(row);
    }
    finishSection("other", other.size(), QString::number(other.size()));

    // Removed links
    rows = m_rows["ignored"];
    clear(rows);
    const auto ignored = results.value("ignored").toArray();
    for (const auto &value : ignored) {
        const QString path = value.toString();
        auto *row = rowWidget(QFileInfo(path).fileName(), "in " + QFileInfo(path).dir().dirName(), {}, path,
                              m_sections["ignored"]);
        auto *restoreButton = action("Restore", "secondaryBtn", row);
        restoreButton->setAccessibleName("Restore " + path);
        connect(restoreButton, &QPushButton::clicked, this, [this, path] { restore(path); });
        row->findChild<QHBoxLayout *>()->addWidget(restoreButton);
        rows->addWidget(row);
    }
    finishSection("ignored", ignored.size(), QString::number(ignored.size()));
    emit resultsChanged();
}

QStringList DeviceFilesView::sectionOrder() const { return m_order; }

int DeviceFilesView::visibleRows(const QString &section) const {
    int shown = 0;
    if (auto *rows = m_rows.value(section))
        for (int i = 0; i < rows->count(); ++i)
            if (auto *row = rows->itemAt(i)->widget(); row && !row->isHidden()) ++shown;
    return shown;
}

QPushButton *DeviceFilesView::showAllButton(const QString &section) const {
    auto *more = m_showAll.value(section);
    return more && !more->isHidden() ? more : nullptr;
}

void DeviceFilesView::scan(bool all) {
    if (!m_client || !m_client->isReady()) return;
    QPointer<DeviceFilesView> self(this);
    m_client->post("/storage/scan", QJsonObject{{"places", all ? "all" : "known"}},
                   [self](int status, const QJsonDocument &doc) {
        if (!self) return;
        if (status != 202) { self->showError("start a scan", status, doc.object()); return; }
        self->m_poll->start();
        self->refresh();
    });
}

void DeviceFilesView::addFolder() {
    const QString folder = QFileDialog::getExistingDirectory(this, "Choose a folder to scan for models and datasets",
                                                             QDir::homePath());
    if (folder.isEmpty() || !m_client || !m_client->isReady()) return;
    QPointer<DeviceFilesView> self(this);
    m_client->post("/storage/folders", QJsonObject{{"path", folder}}, [self](int status, const QJsonDocument &doc) {
        if (!self) return;
        if (status != 201) { self->showError("add that folder", status, doc.object()); return; }
        self->scan(true);
    });
}

void DeviceFilesView::removeFolder(const QString &path, int links) {
    const QString message = links
        ? QString("Stop scanning %1?\n\n%2 linked item%3 found there leave your library. The files stay where they are.")
              .arg(Linked::shortPath(path)).arg(links).arg(links == 1 ? "" : "s")
        : QString("Stop scanning %1?").arg(Linked::shortPath(path));
    if (!Ui::confirmRemoval(this, "Remove folder from scanning?", message, "Remove")) return;
    QPointer<DeviceFilesView> self(this);
    m_client->remove("/storage/folders?" + query({{"path", path}}), [self](int status, const QJsonDocument &doc) {
        if (!self) return;
        if (status != 200) { self->showError("remove that folder", status, doc.object()); return; }
        emit self->librariesChanged();
        self->refresh();
    });
}

void DeviceFilesView::deleteLeftovers(const QString &id, qint64 bytes, const QString &what) {
    if (m_busy || !m_client || !m_client->isReady()) return;
    const QString message = QString("Delete %1?\n\nThis frees about %2 from the Hugging Face cache. "
                                    "Models in your library are not affected.").arg(what, bytesText(bytes));
    if (!Ui::confirmRemoval(this, "Delete leftovers?", message)) return;
    m_busy = true;
    setResults(m_results);
    QPointer<DeviceFilesView> self(this);
    // "all" names the scan the user confirmed: a newer scan's items are never deleted unseen.
    const QString path = id.isEmpty()
        ? "/storage/leftovers?" + query({{"all", "true"}, {"generation", QString::number(m_results.value("generation").toInt())}})
        : "/storage/leftovers?" + query({{"id", id}});
    m_client->remove(path, [self](int status, const QJsonDocument &doc) {
        if (!self) return;
        self->m_busy = false;
        if (status != 200) self->showError("delete those leftovers", status, doc.object());
        self->refresh();
    });
}

void DeviceFilesView::deleteOther(const QString &id, const QString &label, qint64 bytes) {
    if (m_busy || !m_client || !m_client->isReady()) return;
    const QString message = QString("Delete %1?\n\nThis frees about %2. Another tool downloaded it; it downloads "
                                    "it again if it needs it.").arg(label, bytesText(bytes));
    if (!Ui::confirmRemoval(this, "Delete data?", message)) return;
    m_busy = true;
    QPointer<DeviceFilesView> self(this);
    m_client->remove("/storage/other?" + query({{"id", id}}), [self](int status, const QJsonDocument &doc) {
        if (!self) return;
        self->m_busy = false;
        if (status != 200) self->showError("delete that data", status, doc.object());
        self->refresh();
    });
}

void DeviceFilesView::deleteFile(const QJsonObject &item) {
    if (m_busy || !m_client || !m_client->isReady()) return;
    if (!Ui::confirmRemoval(this, "Delete from this computer?", deleteFileMessage(item))) return;
    m_busy = true;
    QPointer<DeviceFilesView> self(this);
    m_client->remove("/storage/file?" + query({{"kind", item.value("kind").toString()}, {"id", item.value("id").toString()}}),
                     [self](int status, const QJsonDocument &doc) {
        if (!self) return;
        self->m_busy = false;
        if (status != 200) self->showError("delete that file", status, doc.object());
        emit self->librariesChanged();
        self->refresh();
    });
}

void DeviceFilesView::restore(const QString &path) {
    QPointer<DeviceFilesView> self(this);
    m_client->post("/storage/ignored/restore", QJsonObject{{"path", path}}, [self](int status, const QJsonDocument &doc) {
        if (!self) return;
        if (status != 200) { self->showError("restore that item", status, doc.object()); return; }
        self->scan(true);
    });
}

void DeviceFilesView::showError(const QString &what, int status, const QJsonObject &body) {
    const QString detail = body.value("detail").toString();
    m_summary->setText(QString("Could not %1: %2").arg(what, detail.isEmpty() ? QString("HTTP %1").arg(status) : detail));
}

