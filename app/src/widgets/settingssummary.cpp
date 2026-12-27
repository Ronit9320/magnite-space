#include "widgets/busydots.h"
#include "widgets/settingssummary.h"
#include "theme.h"
#include "widgets/button.h"
#include "widgets/uikit.h"
#include <QCoreApplication>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

namespace {
QLabel* text(const QString& value, const char* name) {
    auto* label = new QLabel(value);
    label->setObjectName(name);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setMinimumWidth(0);
    return label;
}
QFrame* metricCard(const QString& title, QLabel** value) {
    auto* card = new QFrame;
    card->setObjectName("settingsMetric");
    auto* body = new QVBoxLayout(card);
    body->setContentsMargins(14, 12, 14, 12);
    body->setSpacing(7);
    body->addWidget(text(title, "settingsHint"));
    *value = text("—", "settingsMetricValue");
    body->addWidget(*value);
    return card;
}
QString fileSizeText(const QJsonValue& value) {
    return value.isDouble() ? QLocale().formattedDataSize(qint64(value.toDouble()))
                            : QString("Unknown");
}
} // namespace
class StorageDistribution : public QWidget {
  public:
    explicit StorageDistribution(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName("settingsStorageDistribution");
        setFixedHeight(8);
        setAccessibleName("Storage distribution");
    }
    // models, workspace, other used, free. Without disk capacity the last two are zero and the
    // bar divides only the measured files between models and workspace.
    void setSegments(const QList<double>& segments) {
        m_segments = segments;
        update();
    }
    QList<double> segments() const { return m_segments; }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath clip;
        clip.addRoundedRect(QRectF(rect()), 4, 4);
        p.setClipPath(clip);
        // The free portion is the bare track, so the bar reads as the whole disk.
        p.fillRect(rect(), QColor(Theme::meterTrack()));
        double total = 0;
        for (double value : m_segments)
            total += value;
        if (total <= 0)
            return;
        const QColor colors[3] = {QColor(Theme::accentPrimary()), QColor(Theme::comparisonSeries()),
                                  QColor(Theme::textMuted())};
        qreal x = 0;
        for (int i = 0; i < 3 && i < m_segments.size(); ++i) {
            if (m_segments[i] <= 0)
                continue;
            // A measured but tiny share stays visible instead of vanishing below one pixel.
            const qreal w = qMax<qreal>(3, width() * m_segments[i] / total);
            p.fillRect(QRectF(x, 0, w, height()), colors[i]);
            x += w;
        }
    }

  private:
    QList<double> m_segments{0, 0, 0, 0};
};
StorageSummary::StorageSummary(QWidget* parent) : QFrame(parent) {
    setObjectName("settingsStorageOverview");
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(18, 18, 18, 16);
    body->setSpacing(12);
    body->addWidget(text("MEASURED STORAGE", "settingsEyebrow"));
    m_total = text("—", "settingsStorageTotal");
    body->addWidget(m_total);
    m_caption = text("Connect to the local service to measure stored files.", "settingsHint");
    body->addWidget(m_caption);
    m_distribution = new StorageDistribution;
    body->addWidget(m_distribution);
    auto* metrics = new QGridLayout;
    m_metrics = metrics;
    metrics->setSpacing(10);
    auto* models = metricCard("●  Shared model cache", &m_models);
    models->setProperty("metricTone", "models");
    auto* workspace = metricCard("●  Workspace", &m_workspace);
    workspace->setProperty("metricTone", "workspace");
    m_otherCard = metricCard("●  Other used", &m_other);
    m_otherCard->setProperty("metricTone", "other");
    m_otherTitle = m_otherCard->findChildren<QLabel*>().first();
    m_otherCard->setVisible(false);
    metrics->addWidget(models, 0, 0);
    metrics->addWidget(workspace, 0, 1);
    metrics->addWidget(m_otherCard, 0, 2);
    metrics->setColumnStretch(0, 1);
    metrics->setColumnStretch(1, 1);
    metrics->setColumnStretch(2, 0);
    body->addLayout(metrics);
    auto* free = new QHBoxLayout;
    free->addWidget(text("Free on data volume", "settingsHint"), 1);
    m_free = text("Unknown", "settingsStorageFree");
    m_free->setWordWrap(false); // "X of Y" stays on one line; the hint beside it can wrap instead
    free->addWidget(m_free);
    body->addLayout(free);
}
QList<double> StorageSummary::segments() const { return m_distribution->segments(); }
QString StorageSummary::freeText() const { return m_free->text(); }
QString StorageSummary::otherText() const { return m_other->text(); }
QString StorageSummary::otherTitle() const { return m_otherTitle->text(); }
bool StorageSummary::otherHidden() const { return m_otherCard->isHidden(); }
void StorageSummary::setUnavailable(const QString& message) {
    m_caption->setText(message);
    m_total->setText("—");
    m_models->setText("Unknown");
    m_workspace->setText("Unknown");
    m_other->setText("Unknown");
    m_otherCard->setVisible(false);
    m_metrics->setColumnStretch(2, 0);
    m_free->setText("Unknown");
    m_distribution->setSegments({0, 0, 0, 0});
}
void StorageSummary::setMeasurements(const QJsonObject& data) {
    const auto workspace = data["workspace"].toObject(), models = data["models"].toObject();
    const bool combined = data["combined_locations"].toBool();
    const bool complete =
        workspace["complete"].toBool() && (combined || models["complete"].toBool());
    const double workspaceBytes = workspace["bytes"].toDouble(),
                 modelBytes = combined ? 0 : models["bytes"].toDouble();
    m_total->setText((complete ? QString() : QString("At least ")) +
                     fileSizeText(workspaceBytes + modelBytes));
    m_caption->setText(combined ? "App data and model cache share one location."
                                : "Across your workspace and shared model cache.");
    auto measured = [](const QJsonObject& part) {
        return (part["complete"].toBool() ? QString() : QString("≥ ")) +
               fileSizeText(part["bytes"]);
    };
    m_models->setText(combined ? "Included in workspace" : measured(models));
    m_workspace->setText(measured(workspace));

    const bool freeKnown = data["free_bytes"].isDouble();
    const bool capacity = freeKnown && data["disk_total_bytes"].toDouble() > 0;
    QList<double> segments{modelBytes, workspaceBytes, 0, 0};
    if (capacity) {
        const double total = data["disk_total_bytes"].toDouble(), free = data["free_bytes"].toDouble();
        // Capacity is that of the data volume; a cache on another disk does not use it.
        const double modelsOnDisk = data["cache_on_data_volume"].toBool(true) ? modelBytes : 0;
        const double other = qMax(0.0, total - free - modelsOnDisk - workspaceBytes);
        segments = {modelsOnDisk, workspaceBytes, other, free};
        // What is left over also covers anything the bounded scan did not reach.
        m_otherTitle->setText(complete ? "●  Other used" : "●  Other & unscanned");
        m_other->setText((complete ? QString() : QString("≤ ")) + fileSizeText(other));
        m_free->setText(fileSizeText(free) + " of " + fileSizeText(total));
    } else {
        m_free->setText(freeKnown ? fileSizeText(data["free_bytes"]) : QString("Unknown"));
    }
    m_otherCard->setVisible(capacity);
    m_metrics->setColumnStretch(2, capacity ? 1 : 0); // no empty third column without capacity
    m_distribution->setSegments(segments);
    m_distribution->setAccessibleDescription(
        capacity ? "Models: " + m_models->text() + ". Workspace: " + m_workspace->text() +
                       ". Other: " + m_other->text() + ". Free: " + m_free->text() + "."
                 : "Model cache: " + m_models->text() + ". Workspace: " + m_workspace->text() +
                       ". File-size distribution across measured locations, not disk capacity.");
    setAccessibleDescription(
        m_total->text() + " measured files. " +
        (complete ? "Scan complete." : "Partial scan; values are lower bounds."));
}
PackageList::PackageList(QWidget* parent) : QFrame(parent) {
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(14);
    m_packages = new QVBoxLayout;
    m_packages->setSpacing(8);
    body->addLayout(m_packages);
}

DiagnosticsSummary::DiagnosticsSummary(QWidget* parent) : PackageList(parent) {
    setObjectName("settingsDiagnosticsOverview");
    auto* outer = static_cast<QVBoxLayout*>(layout());
    auto* body = new QVBoxLayout;
    outer->insertLayout(0, body);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(14);
    auto* header = new QHBoxLayout;
    header->addWidget(text("LOCAL RUNTIME", "settingsEyebrow"), 1);
    m_status = text("Disconnected", "settingsRuntimeStatus");
    header->addWidget(m_status);
    body->addLayout(header);
    auto* grid = new QGridLayout;
    grid->setSpacing(10);
    grid->addWidget(metricCard("Application", &m_application), 0, 0);
    grid->addWidget(metricCard("Backend", &m_backend), 0, 1);
    grid->addWidget(metricCard("System", &m_system), 1, 0);
    grid->addWidget(metricCard("Python", &m_python), 1, 1);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    body->addLayout(grid);
    auto* device = new QFrame;
    device->setObjectName("settingsMetric");
    auto* deviceBody = new QVBoxLayout(device);
    deviceBody->setContentsMargins(14, 12, 14, 12);
    deviceBody->setSpacing(7);
    deviceBody->addWidget(text("Device & memory", "settingsHint"));
    m_device = text("Unknown", "settingsMetricValue");
    m_memory = text("Measurements unavailable", "settingsHint");
    deviceBody->addWidget(m_device);
    deviceBody->addWidget(m_memory);
    body->addWidget(device);
    body->addWidget(text("Runtime packages", "settingsRowTitle"));
    outer->addWidget(text("Installed packages do not guarantee hardware or model compatibility. "
                         "Installs go to Magnite Space's own packages folder; the app itself is never modified.",
                         "settingsHint"));
    setPackages({});
    m_application->setText(QCoreApplication::applicationVersion());
}
void DiagnosticsSummary::setUnavailable(const QString& message) {
    m_status->setText("Disconnected");
    m_status->setAccessibleDescription(message);
    m_status->setProperty("connected", false);
    m_status->style()->unpolish(m_status);
    m_status->style()->polish(m_status);
    m_backend->setText("Unavailable");
    m_system->setText("Unknown");
    m_python->setText("Unknown");
    m_device->setText("Not measured");
    m_memory->setText(message);
    setPackages({});
    setInstallJob({});
}
void DiagnosticsSummary::setDetails(const QJsonObject& data) {
    m_status->setText("● Connected");
    m_status->setProperty("connected", true);
    m_status->style()->unpolish(m_status);
    m_status->style()->polish(m_status);
    m_status->setAccessibleDescription("Local backend connected");
    m_backend->setText(data["version"].toString("Unknown"));
    m_system->setText(data["system"].toString() + " · " + data["architecture"].toString());
    m_python->setText(data["python"].toString("Unknown"));
    const auto device = data["device"].toObject();
    m_device->setText(device["device"].toString("Unknown"));
    m_memory->setText(fileSizeText(device["total_bytes"]) + " · " +
                      device["kind"].toString("Memory") + " · " +
                      device["accelerator"].toString("Unknown accelerator"));
}
void PackageList::setInstallHandlers(std::function<void(const QJsonObject&)> install,
                                            std::function<void()> cancel) {
    m_install = std::move(install);
    m_cancel = std::move(cancel);
}
void PackageList::setPackages(const QJsonArray& rows) {
    m_rows = rows;
    renderPackages();
}
static QString runningStatus(const QJsonObject& job) {
    const QString phase = job["phase"].toString();
    if (phase == "checking")
        return "Checking…";
    if (phase != "downloading")
        return "Installing…";
    // The total is an estimate, so it grows with the download when it was too low.
    const double done = job["done_bytes"].toDouble(), total = qMax(done, job["total_bytes"].toDouble());
    return QString("Downloading · %1 of about %2 GB").arg(done / 1e9, 0, 'f', 1).arg(total / 1e9, 0, 'f', 1);
}
void PackageList::setInstallJob(const QJsonObject& job) {
    if (m_job == job) return;
    auto before = m_job, after = job;
    before.remove("done_bytes");
    after.remove("done_bytes");
    m_job = job;
    auto* card = m_cards.value(job["id"].toString());
    auto* status = card ? card->findChild<QLabel*>("settingsPackageStatus") : nullptr;
    // Rebuilding the cards would replace Cancel under the pointer at every poll.
    if (before == after && status && job["state"] == "running") {
        status->setText(runningStatus(job));
        return;
    }
    renderPackages();
}
QString PackageList::packageStatus(const QString& id) const {
    auto* card = m_cards.value(id);
    auto* status = card ? card->findChild<QLabel*>("settingsPackageStatus") : nullptr;
    return status ? status->text() : QString();
}
QString PackageList::packageNote(const QString& id) const {
    auto* card = m_cards.value(id);
    auto* note = card ? card->findChild<QLabel*>("settingsPackageNote") : nullptr;
    return note ? note->text() : QString();
}
static QPushButton* packageButton(QFrame* card, const char* kind) {
    if (!card)
        return nullptr;
    for (auto* button : card->findChildren<QPushButton*>())
        if (button->property("packageButton").toString() == kind)
            return button;
    return nullptr;
}
QPushButton* PackageList::installButton(const QString& id) const {
    return packageButton(m_cards.value(id), "install");
}
QPushButton* PackageList::cancelButton() const {
    for (auto* card : m_cards)
        if (auto* cancel = packageButton(card, "cancel"))
            return cancel;
    return nullptr;
}
void PackageList::renderPackages() {
    m_cards.clear();
    while (auto* item = m_packages->takeAt(0)) {
        if (auto* old = item->widget()) {
            old->hide();
            old->setParent(nullptr);
            old->deleteLater();
        }
        delete item;
    }
    if (m_rows.isEmpty()) {
        m_packages->addWidget(text("Package status appears once the local backend is connected.", "settingsHint"));
        return;
    }
    const bool installing = m_job["state"] == "running" || m_job["state"] == "starting";
    bool inBundles = false;
    for (const auto& value : m_rows) {
        const auto row = value.toObject();
        const bool bundle = row["bundle"].toBool();
        if (bundle != inBundles) {
            inBundles = bundle;
            m_packages->addWidget(text(bundle ? "Optional bundles" : "Individual packages", "settingsRowTitle"));
        }
        const QString id = row["id"].toString(), state = row["state"].toString();
        const bool thisJob = m_job["id"].toString() == id;
        const QString jobState = thisJob ? m_job["state"].toString() : QString();
        QString status, tone = "muted", note;
        if (jobState == "starting") {
            status = "Starting…";
            tone = "installing";
        } else if (jobState == "running") {
            status = runningStatus(m_job);
            tone = "installing";
            if (bundle)
                note = m_job["log_tail"].toString().trimmed().section('\n', -2);
        } else if (state == "pending") {
            status = "Restart required";
            note = row["reason"].toString();
        } else if (jobState == "failed") {
            status = "Install failed";
            tone = "failed";
            note = m_job["log_tail"].toString().trimmed();
        } else if (state == "installed") {
            status = bundle ? "Installed" : "Installed · " + row["installed_version"].toString("unknown version");
            tone = "installed";
            note = row["reason"].toString();
        } else if (state == "outdated") {
            status = "Update needed";
            note = row["reason"].toString();
        } else if (state == "missing") {
            status = "Not installed";
            note = row["installable"].toBool() ? row["size_hint"].toString() : row["reason"].toString();
            if (bundle && !row["installable"].toBool() && !row["size_hint"].toString().isEmpty())
                note += "\n" + row["size_hint"].toString();
            if (jobState == "cancelled")
                note = "Install cancelled. " + note;
        } else {
            status = row["reason"].toString("Unavailable");
        }
        auto* card = new QFrame;
        card->setObjectName("settingsPackageCard");
        card->setProperty("packageId", id);
        auto* body = new QVBoxLayout(card);
        body->setContentsMargins(14, 11, 14, 11);
        body->setSpacing(5);
        auto* head = new QHBoxLayout;
        head->addWidget(text(row["label"].toString(id), "settingsRowTitle"), 1);
        if (row["recommended"].toBool() && !thisJob)
            head->addWidget(UiKit::tag("Recommended", "accent", card));
        auto* pill = text(status, "settingsPackageStatus");
        pill->setWordWrap(false); // a status such as "Not available on macOS" stays on one line
        pill->setProperty("packageState", tone);
        head->addWidget(pill);
        body->addLayout(head);
        body->addWidget(text(row["role"].toString(), "settingsHint"));
        if (!note.isEmpty())
            body->addWidget(text(note, "settingsPackageNote"));
        if (jobState == "running") {
            // The total is only an estimate, so the install is shown as busy work, not as a bar.
            auto* busy = new BusyMessage(card);
            body->addWidget(busy);
            busy->start("Installing " + row["label"].toString(id) + "…");
            auto* cancel = new Button("Cancel");
            cancel->setObjectName("secondaryBtn");
            cancel->setProperty("packageButton", "cancel");
            cancel->setAccessibleName("Cancel installing " + row["label"].toString(id));
            QObject::connect(cancel, &QPushButton::clicked, card, [this] { if (m_cancel) m_cancel(); });
            body->addWidget(cancel, 0, Qt::AlignRight);
        } else if ((state == "pending" || row["restart"].toBool()) && m_restart) {
            auto* restart = new Button("Restart now");
            restart->setObjectName("secondaryBtn");
            restart->setProperty("packageButton", "restart");
            restart->setAccessibleName("Restart the local service to finish " + row["label"].toString(id));
            QObject::connect(restart, &QPushButton::clicked, card, [this] { m_restart(); });
            body->addWidget(restart, 0, Qt::AlignRight);
        } else if ((state == "installed" || state == "outdated") && bundle && (row["repairable"].toBool() || row["removable"].toBool())) {
            auto* actions = new QHBoxLayout;
            actions->addStretch();
            for (const QString& action : {QString("repair"), QString("remove")}) {
                if (!row[action == "repair" ? "repairable" : "removable"].toBool())
                    continue;
                const QString verb = action != "repair" ? "Remove" : state == "outdated" ? "Update" : "Repair";
                auto* button = new Button(verb);
                button->setObjectName("secondaryBtn");
                button->setProperty("packageButton", action);
                button->setAccessibleName(verb + " " + row["label"].toString(id));
                button->setEnabled(!installing);
                QObject::connect(button, &QPushButton::clicked, card, [this, row, action] {
                    auto request = row;
                    request["action"] = action;
                    if (m_install)
                        m_install(request);
                });
                actions->addWidget(button);
            }
            body->addLayout(actions);
        } else if (state == "missing" && row["installable"].toBool()) {
            auto* install = new Button(jobState == "failed" ? "Retry" : "Install");
            install->setObjectName("secondaryBtn");
            install->setProperty("packageButton", "install");
            install->setAccessibleName("Install " + row["label"].toString(id));
            install->setEnabled(!installing);
            if (installing)
                install->setToolTip("Another install is in progress.");
            QObject::connect(install, &QPushButton::clicked, card, [this, row] { if (m_install) m_install(row); });
            body->addWidget(install, 0, Qt::AlignRight);
        }
        m_cards.insert(id, card);
        m_packages->addWidget(card);
    }
}
