#include "widgets/runtimesetup.h"
#include "panels/graphicscard.h"
#include "widgets/brandmark.h"
#include "widgets/button.h"
#include "widgets/settingssummary.h"
#include "widgets/uikit.h"

#include <QCoreApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLocale>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>

namespace {
QLabel* line(const QString& text, const char* style) {
    auto* label = new QLabel(text);
    label->setObjectName(style);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setMinimumWidth(0);
    return label;
}

QString capacity(const QJsonValue& value, const QString& suffix) {
    if (!value.isDouble()) return {};
    return QLocale().formattedDataSize(value.toInteger(), 1) + " " + suffix;
}
}

bool RuntimeSetup::shouldOffer(const QSettings& preferences) {
    // These keys predate setup. Theme defaults can be written even on a fresh launch.
    return !preferences.contains("onboarding/completedVersion") &&
           !preferences.contains("updates/highestSequence") &&
           !preferences.contains("profile/nameAsked") && !preferences.contains("panels/Chat");
}

void RuntimeSetup::remember(QSettings& preferences, const QString& choice) {
    preferences.setValue("onboarding/completedVersion", QCoreApplication::applicationVersion());
    preferences.setValue("onboarding/choice", choice);
}

RuntimeSetup::RuntimeSetup(bool firstLaunch, QWidget* parent)
    : QFrame(parent), m_firstLaunch(firstLaunch) {
    setObjectName("runtimeSetup");
    setAccessibleName("Runtime setup");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(12);
    auto* heading = new QHBoxLayout;
    auto* brand = new BrandSymbol;
    brand->setFixedSize(30, 30);
    heading->addWidget(brand);
    heading->setSpacing(12);
    auto* title = line(firstLaunch ? "Set up Magnite Space" : "Runtime setup", "settingsTitle");
    title->setProperty("windowDragRegion", true);
    heading->addWidget(title, 1);
    layout->addLayout(heading);
    m_explanation = line("GGUF models work with the included llama.cpp engine. All downloads below are optional.",
                         "settingsRowTitle");
    layout->addWidget(m_explanation);

    auto* scroll = new QScrollArea;
    scroll->setObjectName("settingsScroll");
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    auto* body = new QVBoxLayout(content);
    body->setContentsMargins(0, 0, 6, 0);
    body->setSpacing(10);
    body->addWidget(UiKit::eyebrow("This computer", content));
    m_machine = line({}, "settingsHint");
    body->addWidget(m_machine);
    m_graphics = new GraphicsCardView;
    body->addWidget(m_graphics);
    m_torch = line({}, "settingsHint");
    body->addWidget(m_torch);
    m_packages = new PackageList;
    body->addWidget(m_packages);
    body->addStretch();
    scroll->setWidget(content);
    layout->addWidget(scroll, 1);

    m_notice = line({}, "settingsHint");
    layout->addWidget(m_notice);
    m_log = new QPlainTextEdit;
    m_log->setReadOnly(true);
    m_log->setAccessibleName("Installation log");
    m_log->setMaximumHeight(88);
    m_log->hide();
    layout->addWidget(m_log);
    layout->addWidget(UiKit::hairline(Qt::Horizontal, this));
    auto* actions = new QHBoxLayout;
    m_details = new Button("Show log");
    m_details->setObjectName("secondaryBtn");
    m_details->hide();
    actions->addWidget(m_details);
    connect(m_details, &Button::clicked, this, [this] {
        const bool show = m_log->isHidden();
        m_log->setVisible(show);
        m_details->setText(show ? "Hide log" : "Show log");
    });
    if (firstLaunch) {
        auto* settings = new Button("Open Settings");
        settings->setObjectName("secondaryBtn");
        actions->addWidget(settings);
        connect(settings, &Button::clicked, this, [this] { finish(true); });
        auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
        escape->setContext(Qt::WidgetWithChildrenShortcut);
        connect(escape, &QShortcut::activated, this, [this] { finish(false); });
    }
    actions->addStretch();
    m_restart = new Button("Restart now");
    m_restart->setObjectName("runtimeRestart");
    m_restart->setAccessibleDescription("Restarts the local service. Magnite Space stays open.");
    m_restart->hide();
    actions->addWidget(m_restart);
    connect(m_restart, &Button::clicked, this, &RuntimeSetup::restartRequested);
    m_continue = new Button(firstLaunch ? "Continue with GGUF" : "Done");
    m_continue->setObjectName("primaryBtn");
    m_continue->setAccessibleDescription("Skip optional downloads. Set up later in Settings, Runtime.");
    actions->addWidget(m_continue);
    layout->addLayout(actions);
    connect(m_continue, &Button::clicked, this, [this] { finish(false); });
    m_packages->setInstallHandlers([this](const QJsonObject& row) {
        m_engaged = true;  // Never dismiss setup underneath a confirmation dialog.
        emit installRequested(row);
    }, [this] { emit cancelRequested(); });
    m_deadline = new QTimer(this);
    m_deadline->setSingleShot(true);
    connect(m_deadline, &QTimer::timeout, this, [this] { setReport({}); });
    probing();
}

void RuntimeSetup::focusContinue() { m_continue->setFocus(Qt::OtherFocusReason); }

void RuntimeSetup::probing() {
    m_packages->hide();
    m_graphics->hide();
    m_choice.clear();
    m_rowStaged = false;
    setJob({});
    m_continue->setText(m_firstLaunch ? "Continue" : "Done");
    m_machine->setText("Checking hardware…");
    m_torch->clear();
    setMessage("You can skip setup and return in Settings → Runtime.");
    m_deadline->start(4000);
}

void RuntimeSetup::restarting() {
    probing();
    m_machine->setText("Restarting the local service…");
    setMessage("This takes a few seconds. You can keep this open.");
    m_deadline->start(60000);
}

void RuntimeSetup::updateRestart() {
    const bool staged = m_jobStaged || m_rowStaged;
    m_restart->setVisible(staged);
    if (staged) setMessage("Restart the local service to finish.");
}

void RuntimeSetup::setReport(const QJsonObject& report) {
    m_deadline->stop();
    const auto engines = report["engines"].toObject();
    const auto gguf = engines["llamacpp"].toObject();
    if (gguf.isEmpty() || !report["bundles"].isArray()) {
        m_machine->setText("Hardware information is unavailable.");
        m_packages->hide();
        m_graphics->hide();
        m_torch->clear();
        setMessage("Try again later in Settings → Runtime.");
        continueIfIdle();
        return;
    }
    QStringList machine{report["cpu"].toObject()["name"].toString(),
                        capacity(report["memory"].toObject()["totalBytes"], "RAM"),
                        capacity(report["disk"].toObject()["appHomeFreeBytes"], "free")};
    auto graphics = gguf;
    auto card = gguf["card"].toObject();
    for (const auto& entry : report["gpus"].toArray()) {
        const auto gpu = entry.toObject();
        QString name = gpu["name"].toString();
        const bool selected = name == card["name"].toString() && gguf["available"].toBool();
        const auto vram = capacity(gpu["vramBytes"], "VRAM");
        if (!vram.isEmpty() && !gpu["integrated"].toBool()) name += " (" + vram + ")";
        if (selected) {
            card["name"] = name;
            graphics["card"] = card;
        } else {
            machine << name;
        }
    }
    machine.removeAll(QString());
    m_machine->setText(machine.join("  ·  "));
    const bool available = gguf["available"].toBool();
    m_explanation->setText(available
        ? "GGUF models work with llama.cpp. You can skip all optional downloads."
        : "GGUF support could not be verified. Check Settings → Diagnostics.");
    m_continue->setText(!m_firstLaunch ? "Done" : available && m_choice.isEmpty() ? "Continue with GGUF" : "Continue");
    graphics["llama"] = gguf["backend"];
    m_graphics->setUseGpu(gguf["use_gpu"].toBool(QSettings().value("engine/useGpu", true).toBool()));
    m_graphics->setState(graphics);
    m_graphics->setVisible(available);
    const auto torch = engines["torch"].toObject();
    const auto build = torch["build"].toString("unknown");
    m_torch->setText(build == "missing" ? "PyTorch is not installed. GGUF chat works without it."
                     : build == "unknown" ? "PyTorch build unknown."
                     : "PyTorch uses a separate " + build.toUpper() + " build for ML features.");
    const auto reason = torch["cudaReason"].toString();
    if (!reason.isEmpty()) m_torch->setText(m_torch->text() + " " + reason);
    QJsonArray rows;
    m_rowStaged = false;
    for (const auto& value : report["bundles"].toArray())
        m_rowStaged |= value.toObject()["state"].toString() == "pending" || value.toObject()["restart"].toBool();
    for (const auto& value : report["bundles"].toArray()) {
        auto row = value.toObject();
        if (!m_feature.isEmpty() && row["id"].toString() != m_feature) continue;
        for (const auto& choice : report["recommendations"].toArray()) {
            const auto item = choice.toObject();
            if (item["id"] == row["id"]) {
                row["recommended"] = item["recommended"];
                if (!item["reason"].toString().isEmpty()) row["role"] = item["reason"];
            }
        }
        rows.append(row);
    }
    m_packages->setPackages(rows);
    m_packages->setVisible(!rows.isEmpty());
    if (rows.isEmpty()) setMessage(m_feature.isEmpty() ? "No optional downloads are suggested for this computer."
                                                        : "This download is unavailable. Check Settings → Diagnostics.");
    else if (!report["installerAvailable"].toBool(true)) setMessage("No package installer is available.");
    else if (!m_engaged) setMessage("You can change this later in Settings → Runtime.");
    updateRestart();
}

void RuntimeSetup::setMessage(const QString& text) {
    m_notice->setText(text);
    m_notice->setVisible(!text.isEmpty());
}

void RuntimeSetup::setJob(const QJsonObject& job) {
    const auto state = job["state"].toString();
    // The shared rows show short status text. Keep verbose output behind Show log here.
    auto compact = job;
    compact.remove("log_tail");
    m_packages->setInstallJob(compact);
    m_packages->setEnabled(!job["restart_required"].toBool());
    const auto log = job["log_tail"].toString().right(4096);
    if (m_log->toPlainText() != log) {
        m_log->setPlainText(log);
        m_log->moveCursor(QTextCursor::End);
    }
    m_details->setVisible(!log.isEmpty());
    if (log.isEmpty()) {
        m_log->hide();
        m_details->setText("Show log");
    }
    if (state == "starting" || state == "running" || state == "done") {
        m_engaged = true;
        m_choice = job["id"].toString();
        if (m_firstLaunch) m_continue->setText("Continue");
        setMessage(state == "starting" ? "Checking the request. You can continue to the workspace."
                   : state == "running" ? "You can continue while the install runs in the background."
                   : job["restart_required"].toBool() ? "Restart the local service to finish."
                   : "Installation complete.");
    } else if (state == "idle" || state.isEmpty()) {
        m_choice.clear();
    } else if (state == "failed" || state == "cancelled") {
        m_choice.clear();
        setMessage(state == "failed" ? "Installation failed. Check the log or try again."
                                     : "Installation cancelled. Your current packages are unchanged.");
    }
    m_jobStaged = job["restart_required"].toBool();
    updateRestart();
}

void RuntimeSetup::continueIfIdle() {
    if (m_firstLaunch && !m_engaged) finish(false);
}

void RuntimeSetup::finish(bool openSettings) {
    if (m_finished) return;
    m_finished = true;
    m_deadline->stop();
    emit finished(m_choice.isEmpty() ? "gguf-only" : m_choice, openSettings);
}
