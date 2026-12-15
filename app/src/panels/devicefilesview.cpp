#include "panels/devicefilesview.h"

#include "backend_client.h"
#include "linkedlabel.h"
#include "widgets/button.h"
#include "widgets/confirmation.h"

#include <QDateTime>
#include <QDesktopServices>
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
const QHash<QString, QString> kLeftoverKinds = {
    {"unfinished", "Unfinished download"}, {"no_weights", "Details only, no model weights"},
    {"unused_file", "File no model uses"}, {"original_weights", "Duplicate original/ weights"},
    {"unfinished_dataset", "Unfinished dataset download"}};
}  // namespace

DeviceFilesView::DeviceFilesView(BackendClient *client, QWidget *parent) : QWidget(parent), m_client(client) {
    setObjectName("deviceFiles");
    auto *body = new QVBoxLayout(this);
    body->setContentsMargins(0, 17, 0, 0);
    body->setSpacing(10);
    auto *header = new QHBoxLayout;
    header->setSpacing(10);
    auto *copy = new QVBoxLayout;
    copy->setSpacing(6);
    copy->addWidget(text("Files on this device", "settingsRowTitle", this));
    m_summary = text("Connect to the local service to look for models and datasets on this computer.",
                     "settingsHint", this);
    copy->addWidget(m_summary);
    header->addLayout(copy, 1);
    m_scan = action("Scan now", "secondaryBtn", this);
    m_scan->setAccessibleName("Scan this computer for models and datasets");
    m_addFolder = action("Scan folder…", "secondaryBtn", this);
    header->addWidget(m_scan, 0, Qt::AlignVCenter);
    header->addWidget(m_addFolder, 0, Qt::AlignVCenter);
    body->addLayout(header);
    connect(m_scan, &QPushButton::clicked, this, [this] { scan(true); });
    connect(m_addFolder, &QPushButton::clicked, this, &DeviceFilesView::addFolder);

    body->addWidget(section("places", "Places scanned"));
    body->addWidget(section("linked", "Linked from other folders"));
    body->addWidget(section("needs", "Needs setup"));
    body->addWidget(section("leftovers", "Leftovers"));
    m_deleteAll = action("Delete all…", "destructiveBtn", this);
    if (auto *title = m_sections["leftovers"]->findChild<QHBoxLayout *>("deviceFilesSectionHeader"))
        title->addWidget(m_deleteAll, 0, Qt::AlignVCenter);
    connect(m_deleteAll, &QPushButton::clicked, this, [this] {
        qint64 total = 0;
        for (const auto &row : m_results.value("leftovers").toArray()) total += bytesOf(row.toObject());
        deleteLeftovers({}, total, QString("all %1 leftovers").arg(m_results.value("leftovers").toArray().size()));
    });
    body->addWidget(section("other", "Other data"));
    body->addWidget(section("ignored", "Removed from your library"));

    m_poll = new QTimer(this);
    m_poll->setInterval(1000);
    connect(m_poll, &QTimer::timeout, this, &DeviceFilesView::refresh);
}

QWidget *DeviceFilesView::section(const QString &name, const QString &title) {
    auto *host = new QWidget(this);
    host->setObjectName("deviceFilesSection");
    auto *layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(0);
    auto *head = new QHBoxLayout;
    head->setObjectName("deviceFilesSectionHeader");
    head->addWidget(text(title, "settingsHint", host), 1);
    layout->addLayout(head);
    auto *rows = new QVBoxLayout;
    rows->setSpacing(0);
    layout->addLayout(rows);
    host->hide();
    m_sections.insert(name, host);
    m_rows.insert(name, rows);
    return host;
}

QWidget *DeviceFilesView::rowWidget(const QString &title, const QString &facts, QWidget *parent) {
    auto *host = new QWidget(parent);
    host->setObjectName("settingsRow");
    auto *row = new QHBoxLayout(host);
    row->setContentsMargins(0, 10, 0, 10);
    row->setSpacing(12);
    auto *copy = new QVBoxLayout;
    copy->setSpacing(4);
    auto *name = text(title, "settingsRowTitle", host);
    name->setTextInteractionFlags(Qt::TextSelectableByMouse);
    copy->addWidget(name);
    if (!facts.isEmpty()) copy->addWidget(text(facts, "settingsHint", host));
    row->addLayout(copy, 1);
    return host;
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

    // Places
    auto *rows = m_rows["places"];
    clear(rows);
    const auto places = results.value("places").toArray();
    for (const auto &value : places) {
        const auto place = value.toObject();
        const QString key = place.value("key").toString(), path = place.value("path").toString();
        QStringList facts{Linked::shortPath(path), bytesText(bytesOf(place))};
        if (place.value("linked").toInt()) facts << QString("%1 linked").arg(place.value("linked").toInt());
        if (place.value("read_only").toBool()) facts << "read only";
        if (results.value("limit_hit").toArray().contains(key)) facts << "too large to scan fully";
        auto *row = rowWidget(place.value("label").toString(), facts.join(" · "), m_sections["places"]);
        if (key.startsWith("user:")) {
            auto *remove = action("Remove", "secondaryBtn", row);
            remove->setAccessibleName("Stop scanning " + path);
            int links = 0;
            for (const auto &item : linked)
                if (item.toObject().value("place").toString() == key) ++links;
            connect(remove, &QPushButton::clicked, this, [this, path, links] { removeFolder(path, links); });
            row->layout()->addWidget(remove);
        }
        rows->addWidget(row);
    }
    m_sections["places"]->setVisible(!places.isEmpty());

    // Linked from other folders
    QSet<QString> readOnly;
    for (const auto &value : places)
        if (value.toObject().value("read_only").toBool()) readOnly << value.toObject().value("key").toString();
    rows = m_rows["linked"];
    clear(rows);
    static const QHash<QString, QString> kinds = {{"model", "Model"}, {"adapter", "Adapter"}, {"dataset", "Dataset"}};
    for (const auto &value : linked) {
        const auto item = value.toObject();
        const QString id = item.value("id").toString(), place = item.value("place").toString();
        QStringList facts{kinds.value(item.value("kind").toString()), Linked::shortPath(item.value("path").toString())};
        if (item.value("missing").toBool()) facts << "missing";
        auto *row = rowWidget(item.value("name").toString(), facts.join(" · "), m_sections["linked"]);
        if (!readOnly.contains(place) && place != "hf_hub" && !item.value("missing").toBool()) {
            auto *remove = action("Delete file…", "destructiveBtn", row);
            remove->setProperty("deleteFileId", id);
            remove->setAccessibleName("Delete the file of " + item.value("name").toString());
            remove->setEnabled(!running && !m_busy);
            connect(remove, &QPushButton::clicked, this, [this, item] { deleteFile(item); });
            row->layout()->addWidget(remove);
        }
        rows->addWidget(row);
    }
    m_sections["linked"]->setVisible(!linked.isEmpty());

    // Needs setup
    rows = m_rows["needs"];
    clear(rows);
    const auto needs = results.value("needs_setup").toArray();
    for (const auto &value : needs) {
        const auto item = value.toObject();
        const QString path = item.value("path").toString();
        auto *row = rowWidget(QFileInfo(path).fileName(),
                              Linked::shortPath(QFileInfo(path).path()) + " · " + bytesText(bytesOf(item)) +
                                  " · choose which columns to train on",
                              m_sections["needs"]);
        auto *setup = action("Set up…", "secondaryBtn", row);
        setup->setAccessibleName("Set up " + path);
        connect(setup, &QPushButton::clicked, this, [this, path] { emit setupRequested(path); });
        row->layout()->addWidget(setup);
        rows->addWidget(row);
    }
    m_sections["needs"]->setVisible(!needs.isEmpty());

    // Leftovers
    rows = m_rows["leftovers"];
    clear(rows);
    for (const auto &value : leftovers) {
        const auto item = value.toObject();
        const QString id = item.value("id").toString(), label = item.value("label").toString();
        auto *row = rowWidget(label, kLeftoverKinds.value(item.value("kind").toString()) + " · " +
                                         bytesText(bytesOf(item)), m_sections["leftovers"]);
        auto *remove = action("Delete", "destructiveBtn", row);
        remove->setAccessibleName("Delete " + label);
        remove->setEnabled(!running && !m_busy);
        const qint64 bytes = bytesOf(item);
        connect(remove, &QPushButton::clicked, this, [this, id, bytes, label] { deleteLeftovers(id, bytes, label); });
        row->layout()->addWidget(remove);
        rows->addWidget(row);
    }
    m_deleteAll->setVisible(leftovers.size() > 1);
    m_deleteAll->setEnabled(!running && !m_busy);
    m_deleteAll->setText(QString("Delete all (%1)…").arg(bytesText(leftoverBytes)));
    m_sections["leftovers"]->setVisible(!leftovers.isEmpty());

    // Other data
    rows = m_rows["other"];
    clear(rows);
    const auto other = results.value("other").toArray();
    for (const auto &value : other) {
        const auto item = value.toObject();
        const QString id = item.value("id").toString(), label = item.value("label").toString(),
                      path = item.value("path").toString();
        auto *row = rowWidget(label, Linked::shortPath(path) + " · " + bytesText(bytesOf(item)), m_sections["other"]);
        auto *show = action("Show in folder", "secondaryBtn", row);
        connect(show, &QPushButton::clicked, this, [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });
        row->layout()->addWidget(show);
        if (item.value("deletable").toBool()) {
            auto *remove = action("Delete…", "destructiveBtn", row);
            remove->setAccessibleName("Delete " + label);
            const qint64 bytes = bytesOf(item);
            connect(remove, &QPushButton::clicked, this, [this, id, label, bytes] { deleteOther(id, label, bytes); });
            row->layout()->addWidget(remove);
        }
        rows->addWidget(row);
    }
    m_sections["other"]->setVisible(!other.isEmpty());

    // Removed links
    rows = m_rows["ignored"];
    clear(rows);
    const auto ignored = results.value("ignored").toArray();
    for (const auto &value : ignored) {
        const QString path = value.toString();
        auto *row = rowWidget(QFileInfo(path).fileName(), Linked::shortPath(QFileInfo(path).path()),
                              m_sections["ignored"]);
        auto *restoreButton = action("Restore", "secondaryBtn", row);
        restoreButton->setAccessibleName("Restore " + path);
        connect(restoreButton, &QPushButton::clicked, this, [this, path] { restore(path); });
        row->layout()->addWidget(restoreButton);
        rows->addWidget(row);
    }
    m_sections["ignored"]->setVisible(!ignored.isEmpty());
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
