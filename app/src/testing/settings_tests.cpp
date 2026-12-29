#include "build_features.h"
#include "testing/settings_tests.h"
#include "testing/textfit.h"
#include "backend_client.h"
#include "linkedlabel.h"
#include "panels/devicefilesview.h"
#include "panels/modelcard.h"
#include "panels/chatpanel.h"
#include "panels/chatstore.h"
#include "panels/graphicscard.h"
#include "panels/gpusetupdialog.h"
#include "panels/settingspanel.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/busydots.h"
#include "widgets/edgescrollbar.h"
#include "widgets/settingssummary.h"
#include "widgets/runtimesetup.h"
#include "widgets/settingswindow.h"
#include "widgets/shortcuts.h"
#include <QApplication>
#include <algorithm>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGraphicsOpacityEffect>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QProgressBar>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScreen>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QTabBar>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>
#include <cstdio>

namespace {
void pump(int ms = 50) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) {
        QApplication::processEvents();
        QThread::msleep(2);
    }
}
void key(QWidget* target, int code, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QKeyEvent event(QEvent::KeyPress, code, modifiers);
    QApplication::sendEvent(target, &event);
}
void answer(const QString& text) {
    QTimer::singleShot(0, qApp, [text] {
        if (auto* box = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
            for (auto* button : box->findChildren<QPushButton *>())
                if (button->text() == text)
                    button->click();
    });
}
} // namespace
int runSettingsChecks(BackendClient* client, const QString& captures) {
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok)
            ++failures;
        fprintf(stderr, "[settings-check] %s %s\n", ok ? "ok:" : "FAIL:", name);
    };
    {
        QTemporaryDir dir;
        QSettings prefs(dir.filePath("launch.ini"), QSettings::IniFormat);
        prefs.setValue("appearance/darkRefinementApplied", true);
        check(RuntimeSetup::shouldOffer(prefs), "theme initialization does not hide first launch");
        prefs.setValue("updates/highestSequence", 1);
        check(!RuntimeSetup::shouldOffer(prefs), "returning users go straight to the workspace");
        prefs.remove("updates/highestSequence");
        RuntimeSetup probing(true);
        int completions = 0;
        QObject::connect(&probing, &RuntimeSetup::finished, [&](const QString& choice, bool) {
            ++completions;
            RuntimeSetup::remember(prefs, choice);
        });
        probing.findChild<QPushButton*>("primaryBtn")->click();
        probing.setReport({});
        probing.continueIfIdle();
        check(completions == 1 && prefs.value("onboarding/choice") == "gguf-only" &&
              !RuntimeSetup::shouldOffer(prefs), "skip works before a reply, persists once and ignores late results");
        RuntimeSetup offline(true), failed(true);
        QObject::connect(&offline, &RuntimeSetup::finished, [&] { ++completions; });
        QObject::connect(&failed, &RuntimeSetup::finished, [&] { ++completions; });
        offline.continueIfIdle();
        failed.setReport({});
        check(completions == 3, "offline and failed probes proceed without user input");
    }
    {
        RuntimeSetup first(true);
        first.resize(660, 580);
        first.show();
        QJsonObject gguf{{"backend", "vulkan"}, {"available", true}, {"use_gpu", false},
                         {"card", QJsonObject{{"name", "NVIDIA GeForce RTX 4080"}}}};
        QJsonObject bundle{{"id", "torch-cuda"}, {"label", "NVIDIA PyTorch acceleration"},
                           {"role", "Use CUDA for Transformers, training and embeddings."},
                           {"size_hint", "Estimated download 6 GB · 12 GB installed"},
                           {"bundle", true}, {"installable", true}, {"state", "missing"}};
        QJsonObject report{{"cpu", QJsonObject{{"name", "AMD Ryzen 9 7900X"}}},
                           {"memory", QJsonObject{{"totalBytes", 34359738368.0}}},
                           {"disk", QJsonObject{{"appHomeFreeBytes", 268435456000.0}}},
                           {"gpus", QJsonArray{QJsonObject{{"name", "NVIDIA GeForce RTX 4080"}, {"vramBytes", 17179869184.0}}}},
                           {"recommendations", QJsonArray{QJsonObject{{"id", "torch-cuda"}, {"recommended", true}}}},
                           {"bundles", QJsonArray{bundle}}};
        auto render = [&] {
            report["engines"] = QJsonObject{{"llamacpp", gguf}, {"torch", QJsonObject{{"build", "cpu"}}}};
            first.setReport(report);
            pump();
        };
        int actions = 0;
        QObject::connect(&first, &RuntimeSetup::installRequested, [&](const QJsonObject&) { ++actions; });
        render();
        auto* gpu = first.findChild<GraphicsCardView*>();
        check(gpu->statusText().contains("Switched off"), "first launch respects disabled GGUF graphics");
        gguf["use_gpu"] = true;
        gguf["restart_needed"] = true;
        render();
        check(gpu->statusText().contains("Restart"), "setup respects a pending graphics restart");
        gguf["restart_needed"] = false;
        render();
        check(gpu->statusText().contains("Vulkan") && !actions, "probing never starts a download");
        check(TextFit::clippedText(&first).isEmpty(), "runtime setup fits the minimum workspace");
        if (!captures.isEmpty()) {
            QDir().mkpath(captures);
            first.grab().save(captures + "/runtime-setup.png");
        }
        {
            report["engines"] = QJsonObject{{"llamacpp", gguf},
                                            {"torch", QJsonObject{{"build", "cpu"}, {"cudaReason", "Update your NVIDIA driver to version 580 or newer."}}}};
            first.setReport(report);
            bool explained = false;
            for (auto* label : first.findChildren<QLabel*>()) explained |= label->text().endsWith("version 580 or newer.");
            check(explained, "setup says why GPU training is not offered");
            render();
        }
        {
            // The one-time offer for people who used the app before runtime setup existed.
            auto offered = bundle;
            offered["downloadBytes"] = 3000000000.0;
            offered["spaceBytes"] = 12700000000.0;
            QJsonObject machine{{"engines", QJsonObject{{"torch", QJsonObject{{"cudaTarget", QJsonObject{{"name", "RTX <b>%2</b>"}}}}}}},
                                {"recommendations", QJsonArray{QJsonObject{{"id", "torch-cuda"}, {"recommended", true}}}},
                                {"bundles", QJsonArray{offered}}};
            QTemporaryDir folder;
            QSettings preferences(folder.filePath("offer.ini"), QSettings::IniFormat);
            check(GpuSetupDialog::shouldAsk(preferences, machine), "an existing NVIDIA user is offered GPU training");
            check(!GpuSetupDialog::shouldAsk(preferences, {}), "no report, no offer");
            preferences.setValue("onboarding/completedVersion", "1");
            check(!GpuSetupDialog::shouldAsk(preferences, machine), "people who saw first-launch setup are not asked again");
            preferences.clear();
            preferences.setValue("gpu/setupOffered", true);
            check(!GpuSetupDialog::shouldAsk(preferences, machine), "the offer appears once");
            preferences.clear();
            auto blocked = machine;
            offered["installable"] = false;
            blocked["bundles"] = QJsonArray{offered};
            check(!GpuSetupDialog::shouldAsk(preferences, blocked), "no offer when it cannot be installed");
            check(GpuSetupDialog::trainingOnProcessor(machine) && !GpuSetupDialog::trainingOnProcessor(blocked),
                  "New training run speaks up while GPU support can be installed");
            offered["state"] = "outdated";
            offered["repairable"] = true;
            blocked["bundles"] = QJsonArray{offered};
            check(GpuSetupDialog::trainingOnProcessor(blocked) && !GpuSetupDialog::shouldAsk(preferences, blocked),
                  "after an update, New training run says GPU support is not in use, without the one-time offer");
            GpuSetupDialog dialog(nullptr, machine);
            auto* body = dialog.findChild<QLabel*>("appMessageBody");
            check(body && body->textFormat() == Qt::PlainText &&
                      body->text() == "Magnite Space found your RTX <b>%2</b>. With GPU support installed, training and adapters run "
                                      "on it instead of the processor. The download is about 3 GB and needs 12.7 GB of free space. "
                                      "You can keep using the app while it downloads.",
                  "the offer names the card and the real sizes as plain text");
            QPushButton* later = nullptr;
            for (auto* button : dialog.findChildren<QPushButton*>())
                if (button->text() == "Not now") later = button;
            check(later && later->isDefault() && !dialog.acceptButton()->isDefault() && dialog.acceptButton()->text() == "Install",
                  "Enter does not start a download by accident");
            dialog.show();
            pump();
            check(TextFit::clippedText(&dialog).isEmpty(), "the offer fits its dialog");
            if (!captures.isEmpty()) dialog.grab().save(captures + "/gpu-setup-offer.png");
        }
        RuntimeSetup focused(false);
        focused.setFeature("rag");
        auto knowledge = bundle;
        knowledge["id"] = "rag";
        knowledge["label"] = "Knowledge and PDF support";
        auto features = report;
        features["bundles"] = QJsonArray{bundle, knowledge};
        focused.setReport(features);
        const auto cards = focused.findChildren<QFrame*>("settingsPackageCard");
        check(cards.size() == 1 && cards.first()->property("packageId") == "rag",
              "Knowledge setup only offers its own bundle");
        focused.setReport(report);
        check(focused.findChildren<QFrame*>("settingsPackageCard").isEmpty(),
              "missing feature never offers a different download");
        bool left = false;
        QObject::connect(&first, &RuntimeSetup::finished, [&] { left = true; });
        auto action = [&](const QString& kind) -> QPushButton* {
            for (auto* button : first.findChildren<QPushButton*>())
                if (button->property("packageButton").toString() == kind) return button;
            return nullptr;
        };
        if (auto* install = action("install")) install->click();
        first.continueIfIdle();
        check(actions == 1 && !left, "a late Hub failure cannot dismiss a chosen install");
        first.setJob({{"state", "running"}, {"id", "torch-cuda"}, {"log_tail", "Downloading"}});
        check(action("cancel") && !action("install"), "first launch exposes cancellation during install");
        first.setJob({{"state", "failed"}, {"id", "torch-cuda"}, {"log_tail", "Offline"}});
        check(action("install") && action("install")->text() == "Retry", "a failed bundle can be retried");
        first.setJob({{"state", "done"}, {"id", "torch-cuda"}, {"restart_required", true}});
        bundle["state"] = "pending";
        bundle["installable"] = false;
        report["bundles"] = QJsonArray{bundle};
        render();
        check(!action("install"), "staged downloads cannot be installed twice");
        {
            auto* restart = first.findChild<QPushButton*>("runtimeRestart");
            int asked = 0;
            QObject::connect(&first, &RuntimeSetup::restartRequested, [&] { ++asked; });
            auto said = [&](const QString& text) {
                for (auto* label : first.findChildren<QLabel*>())
                    if (label->isVisible() && label->text() == text) return true;
                return false;
            };
            check(restart && restart->isVisible() && restart->text() == "Restart now" &&
                      said("Restart the local service to finish."),
                  "a staged change offers Restart now, without closing the app");
            if (restart) restart->click();
            check(asked == 1 && !left, "Restart now asks for the restart and keeps setup open");
            first.restarting();
            check(restart && !restart->isVisible() && said("Restarting the local service…"), "setup says the service is restarting");
            report["bundles"] = QJsonArray{};
            render();
            check(restart && !restart->isVisible(), "nothing to apply, no Restart now");
            auto recovering = bundle;
            recovering["state"] = "installed";
            recovering["restart"] = true;
            report["bundles"] = QJsonArray{recovering};
            render();
            check(restart && restart->isVisible(), "a runtime that waits for recovery offers Restart now too");
            report["bundles"] = QJsonArray{bundle};
        }
        first.probing();
        first.setJob({{"state", "idle"}});
        bundle["state"] = "missing";
        bundle["reason"] = "Insufficient or unknown free disk space.";
        report["bundles"] = QJsonArray{bundle};
        render();
        QStringList visible;
        for (auto* label : first.findChildren<QLabel*>())
            if (label->isVisible()) visible << label->text();
        check(!action("install") && visible.join(" ").contains("6 GB") &&
              visible.join(" ").contains("free disk space"), "reconnection rechecks eligibility and explains disk limits");
        first.findChild<QPushButton*>("primaryBtn")->click();
        check(left, "a restart is never forced by setup");
    }
    {
        // Storage capacity bar: Models | Workspace | Other used | Free, all measured, never guessed.
        constexpr double GiB = 1073741824.0;
        auto size = [](double bytes) { return QLocale().formattedDataSize(qint64(bytes)); };
        auto fixture = [&](bool onVolume, bool complete, QJsonValue free, QJsonValue total) {
            return QJsonObject{{"workspace", QJsonObject{{"bytes", 2 * GiB}, {"complete", complete}}},
                               {"models", QJsonObject{{"bytes", 6 * GiB}, {"complete", true}}},
                               {"combined_locations", false}, {"cache_on_data_volume", onVolume},
                               {"free_bytes", free}, {"disk_total_bytes", total}};
        };
        StorageSummary full;
        full.setMeasurements(fixture(true, true, 20 * GiB, 100 * GiB));
        check(full.segments() == QList<double>({6 * GiB, 2 * GiB, 72 * GiB, 20 * GiB}),
              "storage bar splits the disk into models, workspace, other used and free");
        check(full.freeText() == size(20 * GiB) + " of " + size(100 * GiB), "storage shows free space against disk capacity");
        check(full.otherText() == size(72 * GiB) && full.otherTitle().contains("Other used") && !full.otherHidden(),
              "storage shows what else uses the disk");
        StorageSummary elsewhere;
        elsewhere.setMeasurements(fixture(false, true, 20 * GiB, 100 * GiB));
        check(elsewhere.segments() == QList<double>({0, 2 * GiB, 78 * GiB, 20 * GiB}),
              "a model cache on another volume is not subtracted from this disk");
        StorageSummary partial;
        partial.setMeasurements(fixture(true, false, 20 * GiB, 100 * GiB));
        check(partial.otherTitle().contains("unscanned") && partial.otherText().startsWith("≤"),
              "an incomplete scan labels other used as an upper bound");
        StorageSummary unknown;
        unknown.setMeasurements(fixture(true, true, QJsonValue(), QJsonValue()));
        check(unknown.segments() == QList<double>({6 * GiB, 2 * GiB, 0, 0}) && unknown.freeText() == "Unknown" && unknown.otherHidden(),
              "unknown capacity falls back to the size split without claiming free space");
        StorageSummary racing;
        racing.setMeasurements(fixture(true, true, 95 * GiB, 100 * GiB));
        check(racing.segments()[2] == 0, "measured files larger than disk usage never produce negative other");
    }
    {
        // Runtime packages: status per package, Install only where it can work, one install at a time.
        auto row = [](const char* id, const char* state, const char* version, const char* reason, bool installable) {
            return QJsonObject{{"id", id}, {"label", id}, {"role", "Role of " + QString(id)}, {"state", state},
                               {"installed_version", version[0] ? QJsonValue(version) : QJsonValue()},
                               {"reason", reason[0] ? QJsonValue(reason) : QJsonValue()},
                               {"size_hint", "About 1 GB"}, {"installable", installable}};
        };
        const QJsonArray rows{row("llama.cpp", "installed", "0.3.35", "", false),
                              row("vLLM", "unsupported", "", "Not available on macOS", false),
                              row("torch", "missing", "", "", true),
                              row("PEFT", "blocked", "", "Needs PyTorch first", false)};
        QString installed, cancelled;
        DiagnosticsSummary summary;
        summary.setInstallHandlers([&](const QJsonObject& package) { installed = package["id"].toString(); },
                                   [&] { cancelled = "cancel"; });
        summary.setPackages(rows);
        check(summary.packageStatus("llama.cpp") == "Installed · 0.3.35" && summary.packageStatus("vLLM") == "Not available on macOS" &&
                  summary.packageStatus("torch") == "Not installed" && summary.packageStatus("PEFT") == "Needs PyTorch first",
              "package cards state installed, unsupported, missing and blocked packages plainly");
        check(summary.installButton("torch") && !summary.installButton("llama.cpp") && !summary.installButton("vLLM") && !summary.installButton("PEFT"),
              "only a missing, installable package offers Install");
        summary.installButton("torch")->click();
        check(installed == "torch", "Install hands the chosen package to the panel");
        auto bundle = row("training", "installed", "5.0.1", "", false);
        bundle["bundle"] = true;
        bundle["repairable"] = true;
        bundle["removable"] = true;
        summary.setPackages({bundle});
        auto clickBundle = [&](const QString& action) {
            for (auto* b : summary.findChildren<QPushButton*>()) {
                if (b->property("packageButton").toString() == action) {
                    b->click();
                    return true;
                }
            }
            return false;
        };
        summary.setInstallHandlers([&](const QJsonObject& item) { installed = item["action"].toString(); },
                                   [&] { cancelled = "cancel"; });
        check(clickBundle("repair") && installed == "repair", "a managed bundle offers repair");
        check(clickBundle("remove") && installed == "remove", "a managed bundle offers removal");
        bundle["state"] = "outdated";
        bundle["reason"] = "Update this to match the new version of Magnite Space.";
        summary.setPackages({bundle});
        {
            QStringList verbs, notes;
            for (auto* b : summary.findChildren<QPushButton*>())
                if (!b->property("packageButton").toString().isEmpty()) verbs << b->text();
            for (auto* note : summary.findChildren<QLabel*>("settingsPackageNote")) notes << note->text();
            check(summary.packageStatus("training") == "Update needed" && verbs == QStringList{"Update", "Remove"} &&
                      notes.contains(bundle["reason"].toString()),
                  "a bundle from an earlier version offers Update and says why");
            check(clickBundle("repair") && installed == "repair", "Update replaces the outdated bundle");
        }
        bundle["state"] = "pending";
        bundle["reason"] = "Restart required";
        summary.setPackages({bundle});
        check(summary.packageStatus("training") == "Restart required" && !clickBundle("repair"),
              "staged changes wait for restart");
        check(!clickBundle("restart"), "no Restart now where nobody handles it");
        bool restarted = false;
        summary.setRestartHandler([&] { restarted = true; });
        summary.setPackages({bundle});
        check(clickBundle("restart") && restarted, "a staged change in Diagnostics can restart the local service");
        restarted = false;
        bundle["state"] = "installed";
        bundle["restart"] = true;
        bundle["repairable"] = false;
        bundle["removable"] = false;
        summary.setPackages({bundle});
        check(clickBundle("restart") && restarted, "Diagnostics offers the restart that recovers a runtime");
        summary.setPackages(rows);
        summary.setInstallJob(QJsonObject{{"id", "torch"}, {"state", "running"}, {"log_tail", ""}});
        check(summary.packageStatus("torch") == "Installing…" && summary.cancelButton() && !summary.installButton("torch"),
              "a running install shows progress and Cancel instead of Install");
        {
            bool indeterminate = false;
            for (auto* bar : summary.findChildren<QProgressBar*>())
                indeterminate |= bar->minimum() == 0 && bar->maximum() == 0;
            auto* busy = summary.findChild<BusyMessage*>();
            auto* busyText = busy ? busy->findChild<QLabel*>("busyMessageText") : nullptr;
            check(!indeterminate && busy && !busy->isHidden() && busyText && busyText->text() == "Installing torch…",
                  "a running install names the work beside busy dots, not an endless bar");
        }
        {
            QJsonObject job{{"id", "torch"}, {"state", "running"}, {"log_tail", ""}, {"phase", "downloading"},
                            {"done_bytes", 1200000000.0}, {"total_bytes", 3000000000.0}};
            summary.setInstallJob(job);
            check(summary.packageStatus("torch") == "Downloading · 1.2 of about 3.0 GB", "a download shows how far it is");
            const QPointer<QPushButton> cancel = summary.cancelButton();
            job["done_bytes"] = 1400000000.0;
            summary.setInstallJob(job);
            check(summary.packageStatus("torch") == "Downloading · 1.4 of about 3.0 GB" && cancel &&
                      cancel == summary.cancelButton(),
                  "progress updates in place and keeps the same Cancel button");
            job["done_bytes"] = 3100000000.0;
            summary.setInstallJob(job);
            check(summary.packageStatus("torch") == "Downloading · 3.1 of about 3.1 GB", "a low estimate never reads as over 100%");
            job["phase"] = "installing";
            summary.setInstallJob(job);
            check(summary.packageStatus("torch") == "Installing…", "unpacking follows the download");
            job["phase"] = "checking";
            summary.setInstallJob(job);
            check(summary.packageStatus("torch") == "Checking…", "the final check is named");
        }
        summary.cancelButton()->click();
        check(cancelled == "cancel", "Cancel reaches the panel");
        summary.setPackages(QJsonArray{row("torch", "missing", "", "", true), row("llama.cpp", "missing", "", "", true)});
        check(summary.installButton("llama.cpp") && !summary.installButton("llama.cpp")->isEnabled(),
              "other packages cannot start an install while one is running");
        summary.setInstallJob(QJsonObject{{"id", "torch"}, {"state", "failed"}, {"log_tail", "ERROR: no matching distribution"}});
        check(summary.packageStatus("torch") == "Install failed" && summary.packageNote("torch").contains("no matching distribution") &&
                  summary.installButton("torch")->text() == "Retry",
              "a failed install shows the reason and offers Retry");
        summary.setUnavailable("offline");
        check(!summary.installButton("torch") && !summary.cancelButton(), "no package actions without a backend");
    }
    {
        // Files on this device: linked items say where they live; the scan view lists places,
        // leftovers with their total, and only user folders can be removed from scanning.
        const QString home = "/home/u";
        // Labels show the platform's separators: Windows reads ~\Downloads.
        auto shown = [](const char* text) { return QDir::toNativeSeparators(QString::fromUtf8(text)); };
        const QJsonObject gguf{{"source", "local"}, {"path", "/home/u/Downloads/x.gguf"},
                               {"meta", QJsonObject{{"linked", true}, {"found_in", "downloads"}}}};
        check(Linked::label(gguf, home) == shown("Linked · ~/Downloads"), "a linked GGUF names its folder with ~ for home");
        const QJsonObject folderModel{{"source", "local"}, {"path", "/home/u/models/Qwen2.5-1.5B"},
                                      {"meta", QJsonObject{{"linked", true}}}};
        check(Linked::label(folderModel, home) == shown("Linked · ~/models/Qwen2.5-1.5B"),
              "a linked model folder with dots in its name is shown as the folder itself");
        const QJsonObject adapter{{"path", "/home/u/Projects/Robin_LoRA/general_adapter"}, {"missing", true},
                                  {"meta", QJsonObject{{"linked", true}}}};
        check(Linked::label(adapter, home) == shown("Missing · ~/Projects/Robin_LoRA/general_adapter"),
              "a linked adapter whose files are gone says Missing");
        const QJsonObject dataset{{"source", "linked:/data/a.jsonl?split=x"}, {"format", "jsonl"}, {"path", "/data/a.jsonl"}};
        check(Linked::label(dataset, home) == shown("Linked · /data"), "a linked dataset file names its folder");
        const QJsonObject split{{"source", "linked:/home/u/.cache/huggingface/datasets/o___s/default/0.0.0/abc?split=train"},
                                {"format", "arrow"}};
        check(Linked::label(split, home) == shown("Linked · ~/.cache/huggingface/datasets/o___s/default/0.0.0/abc"),
              "a linked Hugging Face split names its cache folder");
        check(Linked::label(QJsonObject{{"source", "upload"}, {"path", "/x/y.jsonl"}}, home).isEmpty() &&
                  Linked::label(QJsonObject{{"source", "huggingface"}, {"path", "/h"}, {"meta", QJsonObject{}}}, home).isEmpty(),
              "items the app owns get no linked label");

        // Moved (Task 5.1): "a linked adapter without its base model offers Find base model" is a Library check.
        ModelCard missingModel(QJsonObject{{"id", "local:x"}, {"name", "x"}, {"source", "local"}, {"path", "/gone/x.gguf"},
                                           {"missing", true}, {"meta", QJsonObject{{"linked", true}}}}, false);
        bool loadDisabled = false, removeWording = false;
        for (auto* button : missingModel.findChildren<QPushButton*>()) {
            if (button->text() == "Load model") loadDisabled = !button->isEnabled();
            if (button->accessibleName() == "Remove model local:x") removeWording = true;
        }
        check(loadDisabled && removeWording, "a missing linked model cannot be loaded and is removed, not deleted");

        DeviceFilesView view(nullptr);
        const QJsonObject results{
            {"running", false},
            {"last_scan", QJsonObject{{"downloads", "2026-12-15T10:00:00Z"}}},
            {"places", QJsonArray{
                QJsonObject{{"key", "ollama"}, {"label", "Ollama"}, {"path", "/home/u/.ollama/models"}, {"owner", "ollama"},
                            {"read_only", true}, {"bytes", 1000}, {"linked", 0}},
                QJsonObject{{"key", "user:/home/u/Projects"}, {"label", "/home/u/Projects"}, {"path", "/home/u/Projects"},
                            {"owner", "user"}, {"read_only", false}, {"bytes", 50}, {"linked", 1}}}},
            {"linked", QJsonArray{QJsonObject{{"kind", "adapter"}, {"id", "lnk-1"}, {"place", "user:/home/u/Projects"}}}},
            {"needs_setup", QJsonArray{}},
            {"leftovers", QJsonArray{
                QJsonObject{{"id", "a"}, {"kind", "no_weights"}, {"label", "org/a"}, {"bytes", 1000000}},
                QJsonObject{{"id", "b"}, {"kind", "unused_file"}, {"label", "blob"}, {"bytes", 2000000}}}},
            {"other", QJsonArray{}}, {"ignored", QJsonArray{}}, {"limit_hit", QJsonArray{}}};
        view.setResults(results);
        const QString total = QLocale().formattedDataSize(3000000, 1, QLocale::DataSizeTraditionalFormat);
        check(view.deleteAllButton() && !view.deleteAllButton()->isHidden() &&
                  view.deleteAllButton()->text().contains(total),
              "Delete all names the total size of the leftovers");
        check(view.removeFolderButton("/home/u/Projects") && !view.removeFolderButton("/home/u/.ollama/models"),
              "only folders the user added can be removed from scanning");
        check(view.sectionShown("places") && view.sectionShown("leftovers") && !view.sectionShown("needs") &&
                  !view.sectionShown("other") && !view.sectionShown("ignored"),
              "empty scan sections stay hidden");
        check(view.summaryText().contains("1 item linked") && view.summaryText().contains(total),
              "the summary counts linked items and the space leftovers use");
        QJsonObject withLinks = results;
        withLinks["linked"] = QJsonArray{
            QJsonObject{{"kind", "model"}, {"id", "local:a"}, {"name", "tiny"}, {"path", "/home/u/Downloads/tiny.gguf"},
                        {"place", "downloads"}},
            QJsonObject{{"kind", "model"}, {"id", "local:b"}, {"name", "studio"}, {"path", "/home/u/.lmstudio/models/s.gguf"},
                        {"place", "lmstudio"}},
            QJsonObject{{"kind", "dataset"}, {"id", "lnk1"}, {"name", "ultrachat_200k · train_sft"},
                        {"path", "/home/u/.cache/huggingface/datasets/x___ultrachat_200k/default/0.0.0/abc"},
                        {"place", "hf_datasets"}}};
        QJsonArray placesWithStudio = results["places"].toArray();
        placesWithStudio.append(QJsonObject{{"key", "lmstudio"}, {"label", "LM Studio"}, {"path", "/home/u/.lmstudio/models"},
                                            {"read_only", true}, {"bytes", 10}, {"linked", 1}});
        withLinks["places"] = placesWithStudio;
        view.setResults(withLinks);
        check(view.sectionShown("linked") && view.deleteFileButton("local:a") && !view.deleteFileButton("local:b") &&
                  view.deleteFileButton("lnk1"),
              "linked files can be deleted from disk except those another app owns");
        check(view.deleteFileMessage(withLinks["linked"].toArray()[2].toObject()).contains("every split"),
              "deleting a Hugging Face dataset split says the whole downloaded dataset goes");
        {
            QStringList facts;
            for (auto* label : view.findChildren<QLabel*>("deviceFilesFacts")) facts << label->text();
            bool tooltip = false;
            for (auto* row : view.findChildren<QWidget*>("deviceFilesRow"))
                tooltip = tooltip || row->toolTip().contains("/home/u/Downloads/tiny.gguf");
            check(!facts.join("\n").contains("/home/u/") && facts.join("\n").contains("Downloads") && tooltip,
                  "linked rows name the place in one short line; the full path is in the tooltip");
        }
        {
            QJsonObject named = results;
            named["leftovers"] = QJsonArray{QJsonObject{{"id", "c"}, {"kind", "no_weights"}, {"repo", "org/c"},
                                                        {"label", "org/c — details only, no model weights"}, {"bytes", 10}}};
            view.setResults(named);
            QStringList titles;
            for (auto* label : view.findChildren<QLabel*>("settingsRowTitle")) titles << label->text();
            check(titles.contains("org/c") && !titles.join("\n").contains("— details only"),
                  "a leftover's title is its repo; its kind is said once, below it");
            view.setResults(withLinks);
        }
        check(view.sectionOrder().indexOf("leftovers") < view.sectionOrder().indexOf("linked") &&
                  view.sectionOrder().indexOf("linked") < view.sectionOrder().indexOf("places"),
              "sections run from what to act on (leftovers) to reference (places scanned)");
        QJsonArray many;
        for (int i = 0; i < 8; ++i)
            many.append(QJsonObject{{"kind", "adapter"}, {"id", QString("lnk-%1").arg(i)}, {"name", QString("a%1").arg(i)},
                                    {"path", QString("/home/u/Projects/a%1").arg(i)}, {"place", "user:/home/u/Projects"}});
        QJsonObject long_ = results;
        long_["linked"] = many;
        view.setResults(long_);
        check(view.visibleRows("linked") == 5 && view.showAllButton("linked") &&
                  view.showAllButton("linked")->text().contains("8"),
              "a long section shows five rows and a Show all (8) button");
        view.showAllButton("linked")->click();
        check(view.visibleRows("linked") == 8, "Show all lists every row");
        view.setResults(long_);
        check(view.visibleRows("linked") == 8, "an expanded section stays expanded when results refresh");
        QJsonObject one = results;
        one["leftovers"] = QJsonArray{results["leftovers"].toArray().first()};
        one["running"] = true;
        view.setResults(one);
        check(view.deleteAllButton()->isHidden() && view.summaryText().startsWith("Scanning"),
              "a single leftover needs no Delete all, and a running scan says so");
    }
    QSettings preferences;
    QMap<QString, QVariant> saved;
    for (const auto& key : preferences.allKeys())
        saved.insert(key, preferences.value(key));
    const bool wasDark = Theme::isDark();
    QTemporaryDir data;
    ChatStore store(data.path() + "/chats");
    ChatTree tree;
    auto user = tree.addChild(ChatTree::kRoot, "user", "hello");
    tree.addChild(user, "assistant", "original");
    tree.addChild(user, "assistant", "alternative");
    const QString id = store.create();
    check(store.save(id, tree), "prepare a branched chat");
    check(store.rename(id, "Custom export title"), "prepare chat metadata");
    QJsonObject exported;
    QString error;
    check(store.exportAll(&exported, &error), "export all chats succeeds");
    const auto record = exported["chats"].toArray().first().toObject();
    check(record["tree"].toObject() == tree.toJson() && record["title"] == "Custom export title" &&
              record["customTitle"] == true,
          "export preserves inactive branches and metadata");
    QFile broken(store.directory() + "/" + id + ".json");
    check(broken.open(QIODevice::WriteOnly), "open chat corruption fixture");
    broken.write("{broken");
    broken.close();
    check(!store.exportAll(&exported, &error) && !error.isEmpty(),
          "unreadable listed chats fail export instead of silently disappearing");
    check(store.save(id, tree), "restore chat fixture");
    ChatPanel chat;
    chat.setChatStore(&store);
    check(chat.openChat(id), "open the chat before testing bulk deletion");
    SettingsPanel panel;
    panel.setBackendClient(client);
    panel.setChatContext(&store, &chat);
    panel.setRuntimeLogs([] { return QString("Local diagnostic test message"); });
    QWidget workspace;
    workspace.resize(1280, 820);
    workspace.show();
    // Parent the panel before processing events so it inherits its window’s theme.
    SettingsWindow window(&panel, &workspace);
    {
        // A terminal backend failure removes the startup page during the nested confirmation loop.
        BackendClient reconnect;
        reconnect.setBaseUrl(client->baseUrl());
        SettingsPanel controller;
        controller.setBackendClient(&reconnect);
        auto* page = new QWidget(&workspace);
        auto* setup = controller.createRuntimeSetup(true, page);
        bool checked = false;
        QTimer::singleShot(0, setup, [&] {
            auto* confirmation = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!confirmation) return;
            checked = true;
            const bool stable = confirmation->parentWidget() == &workspace;
            check(stable, "install confirmation is owned by the surviving workspace window");
            reconnect.setBaseUrl({});
            check(!confirmation->isVisible(), "disconnect dismisses setup confirmation before page teardown");
            if (confirmation->isVisible()) confirmation->reject();
            if (stable) delete page;
        });
        setup->installRequested({{"id", "rag"}, {"bundle", true}, {"label", "Knowledge"}});
        check(checked, "a bundle always requires confirmation");
    }
    {
        bool asked = false, progress = false;
        QTimer::singleShot(400, &panel, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            asked = dialog->objectName() == "appMessageDialog";
            for (auto* button : dialog->findChildren<QPushButton*>())
                if (button->property("packageButton").toString() == "cancel") {
                    progress = true;
                    button->click();
                    break;
                }
            pump(300);
            dialog->reject();
        });
        panel.installGpuTraining(&workspace, {{"id", "torch-cuda"}, {"bundle", true}, {"label", "NVIDIA PyTorch acceleration"}});
        check(!asked && progress, "accepting the offer installs at once and shows its progress");
        pump(300);
        QString sentence;
        QTimer::singleShot(0, &panel, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            if (auto* body = dialog->findChild<QLabel*>("appMessageBody")) sentence = body->text();
            dialog->reject();
        });
        auto* sized = panel.createRuntimeSetup(true, &workspace);
        sized->installRequested({{"id", "rag"}, {"bundle", true}, {"label", "Knowledge"},
                                 {"size_hint", "Estimated download 3 GB · 5.7 GB installed"}});
        delete sized;
        check(sentence.contains("(estimated download 3 GB · 5.7 GB installed)"), "the confirmation keeps the units as written");
        auto* first = panel.createRuntimeSetup(true, &workspace);
        QString choice;
        QObject::connect(first, &RuntimeSetup::finished, [&](const QString& id) { choice = id; });
        answer("Install");
        first->installRequested({{"id", "rag"}, {"bundle", true}, {"label", "Knowledge"}});
        first->findChild<QPushButton*>("primaryBtn")->click();
        check(choice == "rag", "Continue records consent even before the installer acknowledges the request");
        delete first;
        auto* reopened = panel.createRuntimeSetup(false, &workspace);
        pump(500);
        QPushButton* cancel = nullptr;
        for (auto* button : reopened->findChildren<QPushButton*>())
            if (button->property("packageButton").toString() == "cancel") cancel = button;
        check(cancel, "immediate setup re-entry retains the running package and cancellation");
        if (cancel) cancel->click();
        else reopened->cancelRequested();
        pump(400);
        delete reopened;
    }
    window.openSettings();
    pump();
    check(!window.isWindow() && window.isVisible() && panel.isVisible() && window.parentWidget() == &workspace,
          "settings opens inside the workspace window");
    {
        auto* setupButton = panel.findChild<QPushButton*>("openRuntimeSetup");
        check(setupButton, "Runtime can reopen optional setup");
        if (setupButton) {
            panel.selectCategory(3);
            QTimer::singleShot(300, &panel, [&] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!dialog) return;
                auto* setup = dialog->findChild<QFrame*>("runtimeSetup");
                auto* graphics = setup ? setup->findChild<GraphicsCardView*>() : nullptr;
                check(graphics && graphics->statusText().contains("Vulkan"), "setup reports existing Vulkan support");
                QStringList lines;
                if (setup)
                    for (auto* line : setup->findChildren<QLabel*>()) lines << line->text();
                check(lines.join(" ").contains("PyTorch") && lines.join(" ").contains("Test CPU"),
                      "setup shows hardware and PyTorch separately");
                check(lines.contains("Recommended"), "setup marks the recommended optional download");
                auto findAction = [&](const QString& action) -> QPushButton* {
                    for (auto* button : dialog->findChildren<QPushButton*>())
                        if (button->property("packageButton").toString() == action) return button;
                    return nullptr;
                };
                auto* install = findAction("install");
                check(install, "setup offers an eligible bundle");
                if (install) {
                    answer("Cancel");
                    install->click();
                    pump(200);
                    check(!findAction("cancel"), "declining setup confirmation starts no job");
                    if (auto* optedIn = findAction("install")) {
                        answer("Install");
                        optedIn->click();
                        pump(400);
                        auto* cancel = findAction("cancel");
                        check(cancel, "confirmed setup uses the shared installer");
                        if (cancel) cancel->click();
                        pump(400);
                        check(findAction("install"), "setup allows a retry after cancellation");
                    }
                }
                auto* done = dialog->findChild<QPushButton*>("primaryBtn");
                check(done && done->isEnabled(), "setup can close without an install");
                if (done) done->click();
                else dialog->reject();
            });
            setupButton->click();
            panel.selectCategory(0);
        }
    }
    {
        // 1180 × 820 for long lists (the old size was 960 × 720), or as much of it as the
        // workspace leaves, never below its minimum size.
        const QSize room = workspace.size() - QSize(40, 40);
        const QSize wanted = QSize(1180, 820).boundedTo(room).expandedTo(window.minimumSize());
        auto text = [](const QSize& size) { return QString("%1 × %2").arg(size.width()).arg(size.height()); };
        check(window.size() == wanted, ("settings opens at 1180 × 820, or the room the workspace leaves: " +
                                        text(window.size()) + " in " + text(workspace.size()) + ", wanted " + text(wanted))
                                           .toUtf8().constData());
    }
    auto* pages = panel.findChild<QStackedWidget*>("settingsPages");
    check(pages && pages->count() == 9, "all nine categories exist, including Profile");
    {
        // Storage & privacy holds three tabs; Files on this device is one of them, not a menu entry.
        auto* files = panel.findChild<DeviceFilesView*>("deviceFiles");
        auto* tabs = panel.findChild<QTabBar*>("storageTabs");
        check(files && pages->widget(4)->isAncestorOf(files) && tabs && tabs->count() == 3 &&
                  tabs->tabText(1) == "Files on this device",
              "Files on this device is a tab inside Storage & privacy");
        bool listed = false;
        for (auto* item : panel.findChildren<QPushButton*>("settingsCategory"))
            listed = listed || item->accessibleName() == "Files on this device";
        check(!listed, "Files on this device is not a separate Settings menu entry");
        panel.selectCategory(4);
        panel.selectStorageTab(1);
        pump();
        if (!captures.isEmpty())
            window.grab().save(captures + "/settings-storage-files.png");
        check(tabs->tabText(2) == "Account && privacy" &&
                  tabs->tabRect(2).width() >= tabs->fontMetrics().horizontalAdvance("Account & privacy"),
              "the Account & privacy tab shows its whole name, with a literal &");
        check(tabs->currentIndex() == 1 && files->isVisibleTo(&panel) &&
                  !panel.findChild<QLineEdit*>("settingsDataDirectory")->isVisibleTo(&panel),
              "the Files tab shows the scan and hides the storage controls");
        panel.selectStorageTab(0);
        pump();
        auto* save = panel.findChild<QPushButton*>("settingsStorageSave");
        auto* dir = panel.findChild<QLineEdit*>("settingsDataDirectory");
        check(save && dir && save->isVisibleTo(&panel) && qAbs(save->mapTo(&panel, QPoint()).y() - dir->mapTo(&panel, QPoint()).y()) < 12,
              "the data folder field, Browse and Save sit on one line");
        int groups = 0;
        for (auto* group : pages->widget(4)->findChildren<QFrame*>("settingsCard"))
            if (group->isVisibleTo(&panel)) ++groups;
        check(groups >= 2, "storage controls are grouped into cards (data folder, model files)");
        panel.selectCategory(0);
    }
    {
        // Text-fit guard: every Settings category at every interface size, in both themes.
        QSettings guardSettings;
        const QVariant storedSize = guardSettings.value("appearance/interfaceSize");
        const bool wasDark = Theme::isDark();
        for (int size : {1, 0, 2})
            for (bool dark : {true, false}) {
                guardSettings.setValue("appearance/interfaceSize", size);
                Theme::applyPreferences();
                Theme::setDark(dark);
                pump(80);
                for (int category = 0; category < pages->count(); ++category) {
                    panel.selectCategory(category);
                    pump(80);
                    // Profile fills in from an asynchronous request; measure once it has answered
                    // and Qt has run the layout pass for the new text (slow CI runners lag behind).
                    for (int waited = 0; panel.profileLoading() && waited < 3000; waited += 20)
                        pump(20);
                    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
                    pump(20);
                    const auto found = TextFit::clippedText(&panel);
                    check(found.isEmpty(), qPrintable(TextFit::describe(QString("%1 %2").arg(TextFit::sizeName(size), dark ? "dark" : "light"),
                                                                       QString("settings category %1").arg(category), found)));
                    if (size == 2 && !captures.isEmpty())
                        check(panel.grab().save(captures + QString("/large-settings-%1-%2.png").arg(dark ? "dark" : "light").arg(category)), "capture settings category at Large");
                }
            }
        {
            // A short window at Large: the sidebar scrolls instead of squeezing its labels
            // (fonts with taller line spacing, e.g. on Ubuntu 22.04, need more room).
            guardSettings.setValue("appearance/interfaceSize", 2);
            Theme::applyPreferences();
            workspace.resize(1280, 600);
            pump(80);
            panel.selectCategory(0);
            pump(80);
            const auto found = TextFit::clippedText(&panel);
            check(found.isEmpty(), qPrintable(TextFit::describe("Large short window", "settings sidebar", found)));
            workspace.resize(1280, 820);
            pump(80);
        }
        if (storedSize.isValid()) guardSettings.setValue("appearance/interfaceSize", storedSize);
        else guardSettings.remove("appearance/interfaceSize");
        Theme::applyPreferences();
        Theme::setDark(wasDark);
        panel.selectCategory(0);
        pump(80);
    }
    for (int waited = 0; client && !client->isReady() && waited < 4000; waited += 100)
        pump(100);
    check(client && client->isReady(), "fixture backend is connected for the runtime-package flow");
    if (client && client->isReady()) {
        {   // Settings → Runtime → Graphics card, from the service and with every state it can report.
            panel.showGraphicsCard();
            panel.refreshDetails();
            pump(400);
            auto* view = panel.findChild<GraphicsCardView*>();
            check(view && view->property("searchHit").toBool(), "graphics help targets the existing GGUF card");
            auto* toggle = panel.findChild<QCheckBox*>("useGpuToggle");
            check(view && toggle, "Runtime has a graphics card section");
            if (view && toggle) {
                check(view->cardName() == "AMD Radeon RX 7800 XT" &&
                          view->statusText() == "GGUF models run on this card (Vulkan)." && toggle->isEnabled() &&
                          toggle->isChecked(), "the section names the card and what runs on it");
                int saved = 0;
                const auto link = QObject::connect(&panel, &SettingsPanel::settingsChanged, &panel, [&saved] { ++saved; });
                toggle->setChecked(false);
                check(!QSettings().value("engine/useGpu", true).toBool() && saved == 1 &&
                          view->statusText() == "Switched off. GGUF models run on the processor.",
                      "switching the card off saves and says so at once");
                toggle->setChecked(true);
                QObject::disconnect(link);
                const auto state = [&](const char* json) { view->setState(QJsonDocument::fromJson(json).object()); };
                state(R"({"card":{"name":"RTX <b>3050</b>"},"llama":"cpu","use_gpu":true,"restart_needed":true})");
                check(view->statusText() == "Restart Magnite Space to use this card." && view->cardName() == "RTX <b>3050</b>",
                      "a card switched on after the start asks for a restart, and its name is plain text");
                {   // Switched off, saved, and the app started again: the sentence follows the switch, not the default.
                    QSettings().setValue("engine/useGpu", false);
                    SettingsPanel again;
                    auto* fresh = again.findChild<GraphicsCardView*>();
                    fresh->setState(QJsonDocument::fromJson(R"({"card":{"name":"RTX 3050"},"llama":"cpu","use_gpu":false,"restart_needed":true})").object());
                    check(fresh->statusText() == "Switched off. GGUF models run on the processor.",
                          "a card switched off before the start reads as switched off");
                    again.findChild<QCheckBox*>("useGpuToggle")->setChecked(true);
                    check(fresh->statusText() == "Restart Magnite Space to use this card.",
                          "switching it on then asks for a restart at once");
                    QSettings().setValue("engine/useGpu", true);
                }
                state(R"({"card":{"name":"RTX 3050"},"llama":"cpu","use_gpu":true,"restart_needed":false})");
                check(view->statusText().contains("cannot use this card"), "an installation without card support says so");
                state(R"({"card":null,"llama":"cpu","use_gpu":true,"restart_needed":false})");
                check(view->cardName() == "No supported graphics card found" &&
                          view->statusText() == "Models run on the processor." && !toggle->isEnabled(),
                      "without a card there is nothing to switch");
                panel.refreshDetails();
                pump(400);
                check(toggle->isEnabled(), "a card found later enables the switch");
                check(TextFit::clippedText(view).isEmpty(), "the graphics card text is not cut off");
            }
            check(isGraphicsCard("VULKAN") && isGraphicsCard("CUDA") && !isGraphicsCard("SYSTEM"),
                  "the Model Hub counts any vendor's card as a graphics card");
        }
        // The panel end to end: confirm, install, see progress, cancel.
        panel.selectCategory(6);
        panel.refreshDetails();
        pump(500);
        auto* packages = static_cast<DiagnosticsSummary*>(panel.findChild<QFrame*>("settingsDiagnosticsOverview"));
        check(packages && packages->packageStatus("torch") == "Not installed" &&
                  packages->packageStatus("vLLM") == "Not available on macOS",
              "diagnostics lists runtime packages from the backend");
        if (packages && packages->installButton("torch")) {
            answer("Cancel");
            packages->installButton("torch")->click();
            pump(300);
            check(packages->packageStatus("torch") == "Not installed", "declining the confirmation starts no install");
            answer("Install");
            packages->installButton("torch")->click();
            pump(500);
            check(packages->packageStatus("torch") == "Installing…" && packages->cancelButton(),
                  "confirming starts the install and shows progress");
            packages->cancelButton()->click();
            pump(800);
            check(packages->packageStatus("torch") == "Not installed" && !packages->cancelButton(),
                  "cancelling returns the package to not installed");
        }
        check(packages && packages->installButton("rag"), "Diagnostics offers eligible bundles");
        if (packages && packages->installButton("rag")) {
            answer("Install");
            packages->installButton("rag")->click();
            pump(500);
            check(packages->packageStatus("rag") == "Installing…" && packages->cancelButton(),
                  "confirmed bundle starts through its own endpoint");
            if (packages->cancelButton())
                packages->cancelButton()->click();
            pump(800);
            check(packages->packageStatus("rag") == "Not installed", "bundle cancellation is reflected");
        }
        panel.selectCategory(0);
    }
    {
        // Headings carry only the title: no tagline above the title, none beneath it, none in the nav.
        const QStringList taglines = {
            "YOUR WORKSPACE", "Make it yours.", "A few details to make Magnite feel like home.",
            "A familiar space, in the light that suits you.", "Shape the way you work with your models.",
            "Choose how models run on your machine.", "A home for your models, chats and documents.",
            "Know when longer tasks need your attention.",
            "Understand your local runtime and troubleshoot problems.",
            "Keep your local workspace up to date."};
        bool clean = true;
        for (int category = 0; category < 9; ++category) {
            panel.selectCategory(category);
            for (auto* label : panel.findChildren<QLabel*>())
                clean = clean && !taglines.contains(label->text());
        }
        check(clean, "settings headings have no taglines above or below the title");
        panel.selectCategory(0);
    }
    {   // Profile: listed first, with a tile for each kind of work.
        const auto first = panel.findChildren<QPushButton*>("settingsCategory");
        QPushButton* top = nullptr;
        for (auto* item : first)
            if (!top || item->mapTo(&panel, QPoint()).y() < top->mapTo(&panel, QPoint()).y()) top = item;
        check(top && top->accessibleName() == "Profile", "Profile is the first Settings category");
        panel.selectCategory(8);
        pump(120);
        int tiles = 0;
        for (auto* tile : panel.findChildren<QFrame*>("settingsMetric"))
            if (tile->property("profileStat").isValid() && tile->isVisible()) ++tiles;
        check(tiles == (Features::blueprintsAndTools ? 8 : 6), "Profile shows every work statistic this build has");
        bool valuesKeepLineHeight = true;
        for (auto* value : panel.findChildren<QLabel*>("settingsProfileValue"))
            valuesKeepLineHeight &= value->minimumHeight() >= value->fontMetrics().height();
        check(valuesKeepLineHeight, "Profile numbers keep their full line height as a minimum");
        panel.selectCategory(0);
    }
    {
        // Sidebar search: results replace the categories, a result opens its page, Escape clears.
        auto* search = panel.findChild<QLineEdit*>("settingsSearch");
        check(search != nullptr, "the sidebar has a settings search field");
        if (search) {
            search->setText("auto-compact");
            pump(60);
            QList<QPushButton*> results;
            for (auto* item : panel.findChildren<QPushButton*>("settingsSearchResult"))
                if (item->isVisibleTo(&panel)) results << item;
            check(results.size() == 1 && results.first()->text() == "Auto-compact",
                  "search finds a setting by its title");
            bool categoriesHidden = true;
            for (auto* item : panel.findChildren<QPushButton*>("settingsCategory"))
                categoriesHidden &= !item->isVisibleTo(&panel);
            check(categoriesHidden, "search results replace the category list");
            if (!results.isEmpty()) results.first()->click();
            pump(60);
            check(pages->currentIndex() == 2, "a search result opens its category");
            search->setText("greeting");
            pump(60);
            bool byDescription = false;
            for (auto* item : panel.findChildren<QPushButton*>("settingsSearchResult"))
                byDescription |= item->isVisibleTo(&panel) && item->text() == "What should we call you?";
            check(byDescription, "search matches words in a setting's description");
            search->setText("no such setting anywhere");
            pump(60);
            int visible = 0;
            for (auto* item : panel.findChildren<QPushButton*>("settingsSearchResult"))
                visible += item->isVisibleTo(&panel);
            check(visible == 0, "an unmatched search shows no results");
            search->setFocus();
            key(search, Qt::Key_Escape);
            pump(60);
            check(search->text().isEmpty() && window.isVisible(),
                  "the first Escape clears the search and keeps Settings open");
            panel.selectCategory(0);
        }
        // Preferences added with the redesign persist like the others.
        auto* inApp = panel.findChild<QCheckBox*>("inAppNoticeToggle");
        auto* confirm = panel.findChild<QCheckBox*>("confirmChatDeleteToggle");
        check(inApp && inApp->isChecked() && confirm && confirm->isChecked(),
              "in-app notifications and delete confirmation are on by default");
        if (inApp && confirm) {
            inApp->setChecked(false);
            confirm->setChecked(false);
            check(!preferences.value("notifications/inApp", true).toBool() &&
                      !preferences.value("chat/confirmDelete", true).toBool(),
                  "in-app notifications and delete confirmation persist when turned off");
            inApp->setChecked(true);
            confirm->setChecked(true);
        }
    }
    for (bool dark : {false, true}) {
        panel.findChild<QComboBox*>("settingsTheme")->setCurrentIndex(dark ? 1 : 0);
        Theme::setDark(dark);
        for (int category = 0; category < 9; ++category) {
            panel.selectCategory(category);
            pump(180);
            auto* scroll = qobject_cast<QScrollArea*>(pages->currentWidget());
            check(scroll && scroll->horizontalScrollBar()->maximum() == 0,
                  "category fits without horizontal scrolling");
            if (!captures.isEmpty()) {
                QDir().mkpath(captures);
                check(
                    window.grab().save(
                        captures +
                        QString("/settings-%1-%2.png").arg(dark ? "dark" : "light").arg(category)),
                    "capture native settings window");
                if (category == 6 && scroll) { // the package list sits below the fold
                    scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
                    pump(120);
                    window.grab().save(captures + QString("/settings-%1-6-bottom.png").arg(dark ? "dark" : "light"));
                    scroll->verticalScrollBar()->setValue(0);
                }
            }
        }
    }
    for (bool dark : {false, true}) {
        panel.findChild<QComboBox*>("settingsTheme")->setCurrentIndex(dark ? 1 : 0);
        panel.selectCategory(0);
        QTimer::singleShot(0, qApp, [&, dark] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            check(dialog && dialog->objectName() == "settingsDetailDialog" &&
                      dialog->windowFlags().testFlag(Qt::FramelessWindowHint),
                  "shortcuts uses the settings frame instead of a system title bar");
            if (dialog) {
                const auto frame = dialog->grab().toImage().convertToFormat(QImage::Format_ARGB32);
                check(qAlpha(frame.pixel(8, frame.height() / 2)) == 255 &&
                          qAlpha(frame.pixel(frame.width() / 2, frame.height() / 2)) == 255,
                      "shortcut dialog surface is opaque in both themes");
                check(qAlpha(frame.pixel(0, 0)) == 0 &&
                          qAlpha(frame.pixel(frame.width() - 1, 0)) == 0,
                      "only rounded exterior corners remain transparent");
                QStringList keycaps;
                for (auto* key : dialog->findChildren<QLabel*>("settingsKeycap"))
                    keycaps << key->text();
                check(keycaps.contains(Shortcuts::settings().toString(QKeySequence::NativeText)) &&
                          keycaps.contains(Shortcuts::newChat().toString(QKeySequence::NativeText)),
                      "reference labels use the same native key sequences as activation");
#ifndef Q_OS_MAC
                check(!keycaps.join(' ').contains(QString::fromUtf8("⌘")),
                      "Windows and Linux shortcut labels omit the Mac Command symbol");
#endif
                if (!captures.isEmpty())
                    frame.save(captures + (dark ? "/settings-shortcuts-dark.png"
                                                : "/settings-shortcuts-light.png"));
                dialog->reject();
            }
        });
        panel.findChild<QPushButton*>("settingsShortcuts")->click();
    }
    panel.selectCategory(1);
    auto* size = panel.findChild<QComboBox*>("settingsInterfaceSize");
    const int defaultSize = panel.findChild<QLabel*>("settingsTitle")->font().pixelSize();
    size->setCurrentIndex(2);
    pump();
    check(preferences.value("appearance/interfaceSize").toInt() == 2 &&
              panel.findChild<QLabel*>("settingsTitle")->font().pixelSize() > defaultSize,
          "large interface size changes actual rendered text and persists");
    size->setCurrentIndex(1);
    auto* theme = panel.findChild<QComboBox*>("settingsTheme");
    theme->setCurrentIndex(0);
    check(!Theme::isDark(), "Light selection applies globally");
    theme->setCurrentIndex(1);
    check(Theme::isDark(), "Dark selection applies globally");
    auto* motion = panel.findChild<QCheckBox*>("reducedMotionToggle");
    motion->setChecked(true);
    panel.selectCategory(2);
    check(panel.findChild<QGraphicsOpacityEffect*>()->opacity() == 1,
          "reduced motion snaps the category transition");
    auto* maximized = panel.findChild<QCheckBox*>("startMaximizedToggle");
    check(maximized && maximized->isChecked() &&
              preferences.value("appearance/startMaximized", true).toBool(),
          "open maximized is on by default");
    if (maximized) {
        maximized->setChecked(false);
        check(!preferences.value("appearance/startMaximized", true).toBool(),
              "open maximized persists when turned off");
        maximized->setChecked(true);
    }
    auto* send = panel.findChild<QComboBox*>("sendKeyCombo");
    send->setCurrentIndex(1);
    auto* input = chat.findChild<QPlainTextEdit*>("chatInput");
    input->setPlainText("hello");
    key(input, Qt::Key_Return);
    check(input->toPlainText().contains('\n'),
          "modified-send preference leaves plain Enter as a new line");
    input->setPlainText("hello");
    key(input, Qt::Key_Return, Qt::ControlModifier);
    check(!input->toPlainText().contains('\n'), "Ctrl/Command+Enter is consumed as a send action");
    panel.selectCategory(4);
    panel.selectStorageTab(2);   // Account & privacy
    {
        // Hugging Face sign-in: the token field is offered only while signed out.
        const QByteArray store = qgetenv("MAGNITE_CREDENTIAL_STORE");
        qputenv("MAGNITE_CREDENTIAL_STORE", "memory");   // never touch a real keyring
        auto* token = panel.findChild<QLineEdit*>("hubAccountToken");
        auto* signIn = panel.findChild<QPushButton*>("hubAccountSignIn");
        auto* signOut = panel.findChild<QPushButton*>("hubAccountSignOut");
        auto* status = panel.findChild<QLabel*>("hubAccountStatus");
        auto waitFor = [&](const QString& text) {
            for (int waited = 0; !status->text().contains(text) && waited < 3000; waited += 20) pump(20);
            return status->text().contains(text);
        };
        panel.refreshDetails();
        check(waitFor("Not signed in") && token->isVisibleTo(&panel) && signIn->isVisibleTo(&panel) &&
                  !signOut->isVisibleTo(&panel),
              "signed out: the token field and Sign in are offered");
        token->setText("hf_fixture");
        signIn->click();
        check(waitFor("fixture-user") && !token->isVisibleTo(&panel) && !signIn->isVisibleTo(&panel) &&
                  signOut->isVisibleTo(&panel) && token->text().isEmpty(),
              "signed in: no token field, only Sign out");
        signOut->click();
        check(waitFor("Not signed in") && token->isVisibleTo(&panel) && !signOut->isVisibleTo(&panel),
              "signing out offers the token field again");
        if (store.isNull()) qunsetenv("MAGNITE_CREDENTIAL_STORE");
        else qputenv("MAGNITE_CREDENTIAL_STORE", store);
    }
    auto* remove = panel.findChild<QPushButton*>("deleteAllChats");
    answer("Cancel");
    remove->click();
    check(store.list().size() == 1, "cancelling bulk deletion preserves chats");
    answer("Delete all chats");
    remove->click();
    check(store.list().isEmpty() && chat.currentChatId().isEmpty(),
          "confirmed bulk deletion updates the store and current chat");
    preferences.setValue("storage/dataDir", data.path());
    preferences.setValue("updates/highestSequence", 88);
    preferences.setValue("gpu/setupOffered", true);
    panel.selectCategory(0);
    answer("Cancel");
    panel.findChild<QPushButton*>("resetPreferencesButton")->click();
    check(preferences.value("chat/sendKey") == "modified",
          "cancelling preference reset preserves values");
    answer("Reset preferences");
    panel.findChild<QPushButton*>("resetPreferencesButton")->click();
    check(!preferences.contains("chat/sendKey") && !preferences.contains("gpu/setupOffered") &&
              preferences.value("storage/dataDir") == data.path() &&
              preferences.value("updates/highestSequence").toInt() == 88,
          "reset preserves storage and updater trust state");
    key(&window, Qt::Key_Escape);
    pump(220);
    check(!window.isVisible(), "Escape closes settings");
    window.openSettings();
    pump();
    check(window.isVisible(), "settings can be reopened");
    window.reject();
    pump(220);
    // The panel is stack-owned; detach before the QDialog is destroyed.
    panel.setParent(nullptr);
    panel.hide();
    preferences.clear();
    for (auto it = saved.begin(); it != saved.end(); ++it)
        preferences.setValue(it.key(), it.value());
    Theme::applyPreferences();
    Theme::setDark(wasDark);
    fprintf(stderr, "[settings-check] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}

int runSettingsThemeChecks(const QString& captures) {
    int failures = 0;
    QSettings preferences;
    const QVariant storedMode = preferences.value("appearance/themeMode");
    const bool wasDark = Theme::isDark();
    // Cards and section headings that do not show the current theme's colours, on one page.
    const auto stale = [](QWidget* page) {
        QStringList found;
        const auto differs = [](const QColor& a, const QColor& b) {
            return qAbs(a.red() - b.red()) + qAbs(a.green() - b.green()) + qAbs(a.blue() - b.blue()) > 12;
        };
        for (auto* frame : page->findChildren<QFrame*>()) {
            const QString name = frame->objectName();
            if (name != "settingsCard" && name != "settingsStorageOverview") continue;
            if (!frame->isVisible() || frame->width() < 20 || frame->height() < 20) continue;
            const QImage image = frame->grab().toImage();
            const qreal ratio = image.devicePixelRatio();
            const QColor fill = image.pixelColor(int(6 * ratio), int(9 * ratio))   /* above the first row, clear of the dividers */;
            if (differs(fill, QColor(Theme::surfaceFill()))) found << name + " is " + fill.name();
        }
        for (auto* heading : page->findChildren<QLabel*>("settingsSectionTitle"))
            if (heading->isVisible() && differs(heading->palette().color(QPalette::WindowText), QColor(Theme::textPrimary())))
                found << "heading \"" + heading->text() + "\" is " + heading->palette().color(QPalette::WindowText).name();
        return found;
    };
    enum Way { OnThePage, OnAppearance, Closed };
    const QStringList ways{"that page open", "Appearance open", "Settings closed"};
    for (const bool startDark : {true, false})
        for (const bool animate : {false, true})
            for (const int way : {OnThePage, OnAppearance, Closed})
                for (const bool visited : {true, false}) {
                    if (way == OnThePage && !visited) continue;
                    if (animate && way != OnAppearance) continue;   // the fade is the same whatever is open
                    preferences.setValue("appearance/themeMode", startDark ? "dark" : "light");
                    Theme::applyPreferences();
                    QWidget workspace;
                    workspace.resize(1280, 820);
                    auto* panel = new SettingsPanel;
                    SettingsWindow window(panel, &workspace);
                    workspace.show();
                    pump(30);
                    auto* pages = panel->findChild<QStackedWidget*>("settingsPages");
                    if (visited) {
                        window.openSettings();
                        for (int page = 0; page < pages->count(); ++page) {
                            panel->selectCategory(page);
                            pump(10);
                        }
                        panel->selectCategory(way == OnThePage ? 4 : 1);
                        pump(30);
                    }
                    if (way == Closed) window.hide();
                    else window.openSettings();
                    preferences.setValue("appearance/themeMode", startDark ? "light" : "dark");
                    Theme::applyPreferences(animate);
                    pump(animate ? Theme::motionThemeMs() + 80 : 30);
                    window.openSettings();
                    QStringList found;
                    for (int page = 0; page < pages->count(); ++page) {
                        panel->selectCategory(page);
                        for (int tab = 0; tab < (page == 4 ? 3 : 1); ++tab) {
                            if (page == 4) panel->selectStorageTab(tab);
                            pump(20);
                            for (const auto& problem : stale(pages->currentWidget()))
                                found << QString("page %1 tab %2: %3").arg(page).arg(tab).arg(problem);
                        }
                    }
                    for (auto* widget : panel->findChildren<QWidget*>())
                        if (widget->styleSheet().size() > 2000)
                            found << QString("%1 %2 keeps its own copy of the theme").arg(widget->metaObject()->className(), widget->objectName());
                    if (!captures.isEmpty() && animate) {
                        QDir().mkpath(captures);
                        panel->selectCategory(4);
                        panel->selectStorageTab(0);
                        pump(40);
                        window.grab().save(captures + QString("/settings-theme-%1-%2-%3.png")
                                                          .arg(startDark ? "to-light" : "to-dark").arg(way).arg(visited));
                    }
                    if (!found.isEmpty()) ++failures;
                    fprintf(stderr, "[settings-theme] %s %s to %s, %s, %s, %s%s%s\n", found.isEmpty() ? "ok:" : "FAIL:",
                            startDark ? "dark" : "light", startDark ? "light" : "dark", qPrintable(ways[way]),
                            visited ? "pages seen before" : "pages never seen", animate ? "animated" : "instant",
                            found.isEmpty() ? "" : " -> ", qPrintable(found.join("; ")));
                    window.hide();
                }
    if (storedMode.isValid()) preferences.setValue("appearance/themeMode", storedMode);
    else preferences.remove("appearance/themeMode");
    Theme::applyPreferences();
    Theme::setDark(wasDark);
    fprintf(stderr, "[settings-theme] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}

int runSettingsFrameChecks(const QString& captures) {
    int failures = 0;
    auto check = [&](bool ok, const QString& name) {
        if (!ok) ++failures;
        fprintf(stderr, "[settings-frame] %s %s\n", ok ? "ok:" : "FAIL:", qPrintable(name));
    };
    {
        // A widget shown before it has a parent is a window for a moment; placed inside another it follows theme changes.
        const bool dark = Theme::isDark();
        QWidget host;
        auto* layout = new QVBoxLayout(&host);
        auto* early = new QFrame;
        early->setObjectName("settingsCard");
        early->setFixedSize(80, 40);
        early->show();
        pump(20);
        layout->addWidget(early);
        host.show();
        pump(20);
        Theme::setDark(!dark);
        pump(20);
        check(early->styleSheet().isEmpty() && early->grab().toImage().pixelColor(40, 20) == QColor(Theme::surfaceFill()),
              "a widget shown before it was placed in a window still follows a theme change");
        Theme::setDark(dark);
    }
    QWidget workspace;
    workspace.resize(1280, 820);
    auto* behind = new QLineEdit(&workspace);
    behind->setGeometry(4, 4, 160, 30);
    auto* workspaceFind = new QShortcut(QKeySequence::Find, &workspace);
    auto* off = new QShortcut(QKeySequence("Ctrl+J"), &workspace);
    off->setEnabled(false);
    auto* list = new QScrollArea(&workspace);
    list->setGeometry(900, 0, 380, 820);
    auto* rows = new QWidget;
    rows->setFixedSize(300, 4000);
    list->setWidget(rows);
    auto* edge = EdgeScrollBar::attach(list);
    auto* panel = new SettingsPanel;
    SettingsWindow window(panel, &workspace);
    workspace.show();
    workspace.activateWindow();
    pump();
    behind->setFocus();
    pump(20);
    check(behind->hasFocus(), "the workspace field has focus before Settings opens");
    const auto windowsBefore = QGuiApplication::topLevelWindows().size();
    window.openSettings();
    panel->selectCategory(4);
    pump();
    check(window.isVisible() && !window.isWindow() && !window.windowHandle() &&
              QGuiApplication::topLevelWindows().size() == windowsBefore,
          "opening Settings creates no window that a title bar could be put on");
    check(window.geometry().center() == workspace.rect().center() && workspace.rect().contains(window.geometry()),
          "Settings is centred inside the workspace");
    const auto inside = [&] {
        auto* focus = QApplication::focusWidget();
        return focus && (focus == &window || window.isAncestorOf(focus));
    };
    check(inside(), "focus moves into Settings");
    for (const bool next : {true, false}) {
        QSet<QWidget*> seen;
        bool stayed = true;
        for (int i = 0; i < 60; ++i) {
            key(QApplication::focusWidget(), next ? Qt::Key_Tab : Qt::Key_Backtab, next ? Qt::NoModifier : Qt::ShiftModifier);
            stayed = stayed && inside();
            seen << QApplication::focusWidget();
        }
        check(stayed && seen.size() > 8, QString("%1 goes round inside Settings (%2 controls)").arg(next ? "Tab" : "Shift+Tab").arg(seen.size()));
    }
    behind->setFocus();
    pump();
    check(inside(), "a workspace field that asks for focus does not take typing away");
    check(!workspaceFind->isEnabled(), "workspace shortcuts rest while Settings is open");
    auto* hit = workspace.childAt(behind->geometry().center());
    check(hit && hit != behind && hit->property("inWindowDialog").toBool(), "clicks beside Settings land on the scrim");
    {
        const QImage image = workspace.grab().toImage();
        const qreal ratio = image.devicePixelRatio();
        const auto at = [&](QPoint p) { return image.pixelColor(int(p.x() * ratio), int(p.y() * ratio)); };
        const QPoint corner = window.geometry().topLeft();
        check(at(corner) == at(corner - QPoint(3, 3)), "outside the rounded corners the scrim shows, not a square edge");
        check(at(corner + QPoint(40, 6)) == QColor(Theme::surfaceFill()), "the surface itself is opaque");
        if (!captures.isEmpty()) {
            QDir().mkpath(captures);
            image.save(captures + "/settings-in-window.png");
        }
        // Beside the dialog nothing may change, however the page is painted: rendered into a painter as --film does, and mid-fade.
        const QRect beside(window.geometry().right() + 4, 200, 1, workspace.height() - 260);
        const auto spills = [&](const QImage& other) {
            for (int y = beside.top(); y < beside.bottom(); y += 5)
                if (other.pixelColor(int(beside.x() * ratio), int(y * ratio)) != at({beside.x(), y})) return true;
            return false;
        };
        QPixmap film(image.size());
        film.setDevicePixelRatio(ratio);
        film.fill(Qt::black);
        {
            QPainter painter(&film);
            workspace.render(&painter, QPoint(), QRegion(), QWidget::DrawWindowBackground | QWidget::DrawChildren);
        }
        check(!spills(film.toImage()), "the page stays inside Settings when the window is filmed");
        auto* effect = panel->findChild<QGraphicsOpacityEffect*>();
        effect->setEnabled(true);
        effect->setOpacity(.5);
        const QImage fading = workspace.grab().toImage();
        effect->setOpacity(1);
        effect->setEnabled(false);
        check(!spills(fading), "the page stays inside Settings while it fades in");
    }
    workspace.resize(1100, 700);
    pump();
    check(window.geometry().center() == workspace.rect().center() && workspace.rect().contains(window.geometry()),
          "Settings stays centred when the workspace is resized");
    {
        // A list that grows behind Settings (a reply still arriving) places its bar again.
        rows->setFixedSize(300, 6000);
        pump();
        const auto* bar = edge->bar();
        QWidget* over = workspace.childAt(bar->geometry().center());
        check(bar->isVisible() && bar->parentWidget() == &workspace && over && over != bar && over->property("inWindowDialog").toBool(),
              "the workspace's scroll bar stays under the scrim");
    }
    key(QApplication::focusWidget(), Qt::Key_Escape);
    pump();
    check(!window.isVisible() && behind->hasFocus() && workspaceFind->isEnabled() && !off->isEnabled() &&
              workspace.childAt(behind->geometry().center()) == behind,
          "Escape closes Settings and gives the workspace its focus, shortcuts and clicks back");
    window.openSettings();
    pump(20);
    check(window.isVisible() && inside(), "Settings opens again");
    window.hide();
    pump(20);
    check(workspaceFind->isEnabled(), "hiding it directly restores the workspace too");
    fprintf(stderr, "[settings-frame] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}
