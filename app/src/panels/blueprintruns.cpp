// BlueprintPanel's Run page: run options and inputs, starting runs, approvals, run detail and history.
// Same class as blueprintpanel.cpp, which keeps the library, editor and canvas.
#include "panels/blueprintpanel.h"
#include "panels/blueprintui.h"
#include "attachments.h"
#include "widgets/attachmenttray.h"
#include "panels/blueprintautomation.h"
#include "panels/blueprintconnections.h"
#include "textformat.h"
#include "panels/blueprintpreview.h"
#include "panels/blueprintbindingfields.h"
#include "panels/blueprintinspector.h"
#include "panels/blueprintlibrarydock.h"
#include "panels/blueprintquickadd.h"
#include "panels/blueprintdetails.h"
#include "panels/blueprintnodedialog.h"
#include "panels/chatbubble.h"
#include "theme.h"
#include "widgets/blueprintscene.h"
#include "widgets/blueprintstyle.h"
#include "widgets/blueprintview.h"
#include "widgets/brandmark.h"
#include "widgets/button.h"
#include "widgets/combobox.h"
#include "widgets/confirmation.h"
#include "widgets/edgescrollbar.h"
#include "widgets/floatingpanel.h"
#include "widgets/settingswindow.h"
#include "widgets/holdpaint.h"
#include "widgets/shortcuts.h"
#include "widgets/spinbox.h"
#include "widgets/surface.h"
#include "widgets/tabwidget.h"
#include <QApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QDialogButtonBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QFileDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QPainter>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QSet>
#include <utility>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <QSettings>
#include <QSignalBlocker>
#include <QShortcut>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

using namespace BlueprintUi;

QWidget *BlueprintPanel::setupRun() {
    auto *page = new QWidget;
    auto *layout = new QHBoxLayout(page);
    layout->setContentsMargins(0, 9, 0, 0);
    layout->setSpacing(16);
    m_traceScroll = scroller(&m_trace);
    m_traceScroll->setObjectName("blueprintRunDetails");
    layout->addWidget(m_traceScroll, 1);
    QVBoxLayout *setup;
    m_runSetup = scroller(&setup);
    m_runSetup->setFixedWidth(306);
    layout->addWidget(m_runSetup);
    auto *card = Surface::card(m_runSetup, "Run setup");
    card->parentWidget()->setObjectName("blueprintRunSetup");
    card->setContentsMargins(16, 14, 16, 16);
    card->setSpacing(6);
    setup->addWidget(card->parentWidget());
    setup->addStretch();
    m_target = new ComboBox;
    m_sample = new ComboBox;
    m_scenario = new ComboBox;
    for (auto *combo : {m_target, m_sample, m_scenario}) {
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(16);
        connect(combo, &ComboBox::currentTextChanged, combo, &QWidget::setToolTip);
    }
    m_sample->addItem("Edited input");
    const auto fixtures = m_preview->fixtures();
    for (const auto &value : fixtures["samples"].toArray()) {
        const auto sample = value.toObject();
        m_sample->addItem(sample["label"].toString(), sampleText(sample));
    }
    for (const auto &value : fixtures["scenarios"].toArray()) {
        const auto scenario = value.toObject();
        m_scenario->addItem(scenario["label"].toString(), scenario["id"].toString());
    }
    Surface::field(card, "Run target", m_target);
    auto makeField = [card](const QString &name, QWidget *editor) {
        auto *field = new QWidget;
        auto *layout = new QVBoxLayout(field);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(5);
        Surface::field(layout, name, editor);
        card->addWidget(field);
        return field;
    };
    m_sampleField = makeField("Sample input", m_sample);
    m_input = new QPlainTextEdit;
    m_input->setAccessibleName("Run input");
    m_input->setFixedHeight(112);
    m_input->setTabChangesFocus(true);
    m_input->installEventFilter(this);
    card->addWidget(m_input);
    // File and folder Inputs: pick the path instead of typing it.
    m_choosePath = action("Choose…");
    m_choosePath->setObjectName("blueprintChoosePath");
    m_choosePath->hide();
    // Its label can carry a long Input name; never let that widen the fixed-width setup column past its
    // viewport (the scroller has no horizontal bar, so the whole card would be cut off on the right).
    m_choosePath->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    card->addWidget(m_choosePath);
    connect(m_choosePath, &Button::clicked, this, &BlueprintPanel::choosePath);
    m_scenarioField = makeField("Fixture scenario", m_scenario);
    m_fixtureNote = wrapped({});
    m_runError = wrapped({}, "blueprintError");
    m_runError->hide();
    card->addWidget(m_fixtureNote);
    card->addWidget(m_runError);
    m_start = action("Start run", true);
    m_start->setObjectName("blueprintStartRun");
    card->addSpacing(4);
    card->addWidget(m_start);
    // Phase 5: run on a schedule or a watched folder, and measure the saved revision against labeled cases.
    m_automate = action("Run automatically…");
    m_automate->setObjectName("blueprintTrigger");
    m_evaluate = action("Evaluate…");
    m_evaluate->setObjectName("blueprintEvaluate");
    card->addWidget(m_automate);
    card->addWidget(m_evaluate);
    connect(m_automate, &Button::clicked, this, [this] { openBlueprintTrigger(*m_preview, this, m_graph); });
    connect(m_evaluate, &Button::clicked, this, [this] { openBlueprintEvaluation(*m_preview, this, m_graph); });
    connect(m_target, &ComboBox::currentIndexChanged, this, &BlueprintPanel::refreshRunOptions);
    connect(m_sample, &ComboBox::activated, this, [this] {
        if (m_sample->currentIndex() > 0) m_input->setPlainText(m_sample->currentData().toString());
        refreshRunOptions();
    });
    connect(m_input, &QPlainTextEdit::textChanged, this, [this] {
        const QSignalBlocker blocker(m_sample);
        m_sample->setCurrentIndex(qMax(0, m_sample->findData(m_input->toPlainText().trimmed())));
        refreshRunOptions();
    });
    connect(m_start, &Button::clicked, this, &BlueprintPanel::startRun);
    return page;
}

void BlueprintPanel::refreshRunOptions() {
    const auto target = m_target->currentData().toString();
    const bool nodeOnly = !target.isEmpty();
    if (m_preview->live()) {
        const auto contracts = BlueprintPreview::inputContracts(m_graph, target);
        m_sampleField->hide();
        m_scenarioField->hide();
        m_input->setVisible(!contracts.isEmpty());
        m_input->setPlaceholderText(inputHint(contracts, nodeOnly));
        auto hint = inputHint(contracts, nodeOnly);
        const bool draft = m_graph["dirty"].toBool() || !m_graph["revision"].toInteger();
        if (draft && !nodeOnly) hint = "Save a revision before starting a full run.\n" + hint;
        if (!m_preview->connected()) hint = "Waiting for the local service.\n" + hint;
        m_fixtureNote->setText(hint);
        m_fixtureNote->show();
        m_start->setText(nodeOnly ? "Test node" : "Start run");
        m_start->setEnabled(m_preview->connected() && !m_starting && (nodeOnly || !draft));
        const auto path = pathInput();
        m_choosePath->setVisible(!nodeOnly && !path.isEmpty());
        if (!path.isEmpty()) {
            const bool file = path["input_type"] == "file";
            m_choosePath->setText(file ? "Choose a file…" : "Choose a folder…");
            m_choosePath->setToolTip(QString(file ? "Choose a file for %1" : "Choose a folder for %1")
                                         .arg(path["name"].toString()));
        }
        const bool saved = m_graph["revision"].toInteger() > 0;
        m_automate->setVisible(saved && !nodeOnly);
        m_evaluate->setVisible(saved && !nodeOnly);
        m_automate->setEnabled(m_preview->connected() && !draft);
        m_evaluate->setEnabled(m_preview->connected());
        return;
    }
    m_choosePath->hide();
    m_automate->hide();
    m_evaluate->hide();
    const bool orderSample = m_preview->usesOrderSample(m_graph, target);
    m_start->setText(nodeOnly ? "Test node" : "Start run");
    m_sampleField->setVisible(orderSample);
    m_scenarioField->setVisible(orderSample);
    if (orderSample) {
        m_input->show();
        m_input->setPlaceholderText("Enter an order message.");
        const QString note = nodeOnly ? "The selected step receives sample values for each input port."
            : "Approval fixtures add a tool request after pricing.";
        m_fixtureNote->setText(m_sample->currentIndex() == 0
            ? note + " Edited input uses the starter sample’s adapter responses." : note);
        m_fixtureNote->show();
        return;
    }
    bool acceptsInput = false;
    for (const auto &value : m_graph["nodes"].toArray()) {
        const auto node = value.toObject();
        const auto code = BlueprintPreview::operationId(node);
        if (!nodeOnly) acceptsInput |= code == "input";
        else if (node["id"].toString() == target)
            acceptsInput = code == "input" || !node["in"].toArray().isEmpty();
    }
    m_input->setVisible(acceptsInput);
    m_input->setPlaceholderText("Enter text or JSON for the input type.");
    m_fixtureNote->setText("Leave the input empty to use a sample value.");
    m_fixtureNote->setVisible(nodeOnly && acceptsInput && BlueprintPreview::operationId(
        findById(m_graph["nodes"].toArray(), target)) != "input");
}

QJsonObject BlueprintPanel::pathInput() const {
    for (const auto &value : m_graph["nodes"].toArray()) {
        const auto node = value.toObject();
        if (BlueprintPreview::operationId(node) == "input" && node["input_type"].toString("json") != "json") return node;
    }
    return {};
}

void BlueprintPanel::choosePath() {
    const auto node = pathInput();
    if (node.isEmpty()) return;
    const auto path = node["input_type"] == "file" ? QFileDialog::getOpenFileName(this, "Choose a file")
                                                   : QFileDialog::getExistingDirectory(this, "Choose a folder");
    if (path.isEmpty()) return;
    const auto contracts = BlueprintPreview::inputContracts(m_graph, {});
    if (contracts.size() == 1) {
        m_input->setPlainText(path);
        return;
    }
    // Several Inputs: keep the others' values and set this one's key in the JSON object.
    auto values = QJsonDocument::fromJson(m_input->toPlainText().toUtf8()).object();
    values[node["id"].toString()] = path;
    m_input->setPlainText(QString::fromUtf8(QJsonDocument(values).toJson(QJsonDocument::Indented)).trimmed());
}

void BlueprintPanel::showTest(const QString &node) {
    if (m_graph.isEmpty()) return;
    showView(BlueprintTopBar::View::TestCases);
    m_runError->hide();
    m_target->setCurrentIndex(qMax(0, m_target->findData(node)));
    m_scenario->setCurrentIndex(0);
    m_input->setPlainText(m_preview->usesOrderSample(m_graph, node) ? m_sample->itemData(1).toString() : QString{});
    refreshRunOptions();
    refreshRun();
}

void BlueprintPanel::startRun() {
    QString error;
    const auto target = m_target->currentData().toString();
    if (m_preview->live()) {
        if (!m_start->isEnabled()) return;
        const auto contracts = BlueprintPreview::inputContracts(m_graph, target);
        const auto input = collectInput(contracts, m_input->toPlainText(), &error);
        m_runError->setText(error);
        m_runError->setVisible(!error.isEmpty());
        if (!error.isEmpty()) return;
        m_starting = true;
        m_start->setEnabled(false);
        const auto nav = m_navigation;
        m_preview->runLive(m_graph, input, target, false,
            [self = QPointer(this), nav](const auto &run, const auto &error) {
                if (!self) return;
                self->m_starting = false;
                self->refreshRunOptions();
                // A canvas run is one start; whatever happens, the next run starts fresh.
                const bool onCanvas = std::exchange(self->m_runOnCanvas, false);
                if (nav != self->m_navigation) return;
                self->m_runError->setText(error);
                self->m_runError->setVisible(!error.isEmpty());
                if (run.isEmpty()) {
                    if (onCanvas && !error.isEmpty()) Ui::showNotice(self->m_canvas, "Run blueprint", error);
                    return;
                }
                self->m_runId = run["id"].toString();
                if (onCanvas) {
                    self->m_canvasRunId = self->m_runId;
                    self->showCanvasRun(run);
                }
                self->m_canGoBack = false;
                self->refreshBar();
                self->refreshRun();
                self->m_traceScroll->verticalScrollBar()->setValue(0);
            });
        return;
    }
    const auto scenario = m_preview->usesOrderSample(m_graph, target) ? m_scenario->currentData().toString() : QString("normal");
    const auto id = m_preview->start(m_graph, m_input->isHidden() ? QString{} : m_input->toPlainText(),
        target, scenario, "Blueprints", &error);
    m_runError->setText(error);
    m_runError->setVisible(!error.isEmpty());
    if (id.isEmpty()) {
        m_runOnCanvas = false;
        return;
    }
    m_runId = id;
    m_comparison = false;
    refreshRun();
    m_traceScroll->verticalScrollBar()->setValue(0);
    if (std::exchange(m_runOnCanvas, false)) {
        m_canvasRunId = id;
        showCanvasRun(m_preview->run(id));
    }
}

void BlueprintPanel::runFromCanvas() {
    if (m_graph.isEmpty() || m_graph["nodes"].toArray().isEmpty()) return;
    if (m_bar->view() != BlueprintTopBar::View::Build) showView(BlueprintTopBar::View::Build);
    // A live full run needs a saved revision; a node test runs the draft.
    const bool fullRun = m_target->currentData().toString().isEmpty();
    if (m_preview->live() && fullRun && (m_graph["dirty"].toBool() || m_graph["revision"].toInteger() == 0)) {
        if (!Ui::confirmAction(m_canvas, "Save a revision", "A full run needs a saved revision. Save one now?",
                               "Save and run"))
            return;
        m_runAfterPublish = true;
        publish();
        return;
    }
    if (m_preview->live() && !m_start->isEnabled()) {
        // The run setup explains what is missing.
        showView(BlueprintTopBar::View::TestCases);
        return;
    }
    if (m_toast) m_toast->hide();
    if (m_canvasApproval) m_canvasApproval->hide();
    m_canvasApprovalKey.clear();
    m_runOnCanvas = true;
    startRun();
    if (!m_runError->text().isEmpty() && m_runError->isVisible()) {
        m_runOnCanvas = false;
        Ui::showNotice(m_canvas, "Run blueprint", m_runError->text());
    }
}

void BlueprintPanel::showCanvasRun(const QJsonObject &run) {
    if (run.isEmpty() || run["id"].toString() != m_canvasRunId) return;
    QHash<QString, QString> states;
    QString active;
    const auto steps = run["steps"].toArray();
    for (int i = 0; i < steps.size(); ++i) {
        const auto step = steps.at(i).toObject();
        const auto status = step["status"].toString();
        if (status.isEmpty() || status == "pending") continue;
        states.insert(step["id"].toString(), status);
        if (active.isEmpty() && status == "running") active = step["id"].toString();
    }
    const int cursor = run["cursor"].toInt(-1);
    if (cursor >= 0 && cursor < steps.size()) active = steps.at(cursor).toObject()["id"].toString();
    m_canvas->setRunStates(states, active);
    QHash<QString, QPair<int, int>> progress;
    for (const auto &value : steps) {
        const auto step = value.toObject();
        const auto counts = step["progress"].toObject();
        if (step["status"] == "running" && counts.contains("total"))
            progress.insert(step["id"].toString(), {counts["done"].toInt(), counts["total"].toInt()});
    }
    m_canvas->setRunProgress(progress);
    showCanvasApprovals(run);
    if (!running(run) && m_toastedRun != m_canvasRunId) {
        m_toastedRun = m_canvasRunId;
        showRunToast(run);
    }
}

void BlueprintPanel::showCanvasApprovals(const QJsonObject &run) {
    QJsonArray waiting;
    if (running(run))
        for (const auto &value : decisionsFor(run))
            if (value.toObject()["status"] == "waiting") waiting.append(value);
    if (waiting.isEmpty()) {
        m_canvasApprovalKey.clear();
        if (m_canvasApproval) m_canvasApproval->hide();
        return;
    }
    if (!m_canvasApproval) {
        m_canvasApproval = new FloatingPanel;
        m_canvasApproval->setObjectName("blueprintCanvasApproval");
        m_canvasApproval->setAccessibleName("Approvals");
        m_canvasApproval->setFixedWidth(440 + 2 * FloatingPanel::shadowMargin());
        auto *layout = new QVBoxLayout(m_canvasApproval);
        layout->setSpacing(8);
        m_canvasApproval->setProperty("ignoredByFit", true);
        // Above the bottom dock, where the run toast appears once the run ends.
        m_canvas->addOverlay(m_canvasApproval, OverlayEdge::Bottom, 72);
    }
    // Rebuild only when the waiting set changes, so countdowns and keyboard focus survive updates.
    QStringList ids;
    for (const auto &value : waiting) ids << value.toObject()["id"].toString();
    const auto key = run["id"].toString() + ":" + ids.join(",");
    if (key != m_canvasApprovalKey) {
        m_canvasApprovalKey = key;
        auto *layout = static_cast<QVBoxLayout *>(m_canvasApproval->layout());
        while (auto *item = layout->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        layout->addWidget(label(waiting.size() == 1 ? "Approval needed" : QString("%1 approvals needed").arg(waiting.size()),
                                "blueprintInspectorTitle"));
        for (const auto &value : waiting) layout->addWidget(approvalView(m_preview, run, value.toObject()));
    }
    m_canvasApproval->show();
    m_canvasApproval->raise();
}

void BlueprintPanel::showRunToast(const QJsonObject &run) {
    if (!m_toast) {
        m_toast = new FloatingPanel;
        m_toast->setObjectName("blueprintRunToast");
        m_toast->setAccessibleName("Run result");
        auto *row = new QHBoxLayout(m_toast);
        m_toastText = label({}, "blueprintToastText");
        row->addWidget(m_toastText);
        auto *open = action("Open in Run history", false, true);
        row->addWidget(open);
        connect(open, &Button::clicked, this, [this] {
            m_toast->hide();
            if (m_fullscreenDialog) m_fullscreenDialog->reject();
            const auto id = m_toast->property("run").toString();
            showView(BlueprintTopBar::View::RunHistory);
            m_runId = id;
            refreshHistory();
        });
        auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), m_toast, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
        connect(escape, &QShortcut::activated, m_toast, &QWidget::hide);
        m_toastTimer = new QTimer(m_toast);
        m_toastTimer->setSingleShot(true);
        m_toastTimer->setInterval(6000);
        connect(m_toastTimer, &QTimer::timeout, m_toast, &QWidget::hide);
        // Above the bottom dock.
        m_toast->setProperty("ignoredByFit", true);
        m_canvas->addOverlay(m_toast, OverlayEdge::Bottom, 72);
    }
    m_toast->setProperty("run", run["id"].toString());
    qint64 total = 0;
    for (const auto &step : run["steps"].toArray()) total += qint64(step.toObject()["duration"].toDouble());
    const auto duration = total > 0 ? " · " + BlueprintPreview::duration(total) : QString();
    m_toastText->setText(BlueprintPreview::statusLabel(run["status"].toString()) + duration);
    m_toast->show();
    m_toast->raise();
    m_toastTimer->start();
}

void BlueprintPanel::openRun(const QString &id) {
    if (m_preview->live()) {
        const auto nav = ++m_navigation;
        const auto display = [self = QPointer(this), nav, id](const auto &run, const auto &error) {
            if (!self || nav != self->m_navigation) return;
            if (!error.isEmpty() && run.isEmpty()) { Ui::showNotice(self, "Inspect run", error); return; }
            self->showRun(id, run);
        };
        // A summary from the run list has no steps yet: wait for them instead of showing an empty trace first.
        auto cached = m_preview->run(id);
        if (!cached["details"].toBool()) cached = {};
        if (!cached.isEmpty()) display(cached, QString{});
        m_preview->loadRun(id, [display, cached](const auto &run, const auto &error) {
            if (cached.isEmpty()) display(run, error);
        });
        return;
    }
    showRun(id, m_preview->run(id));
}

void BlueprintPanel::showRun(const QString &id, const QJsonObject &run) {
    if (run.isEmpty()) return;
    const auto graphId = run["blueprintId"].toString();
    if (m_preview->live() && (m_pages->currentWidget() == m_workspace || showingConversation()) && !graphId.isEmpty() &&
        m_graph["id"] == graphId) {
        // The current editor stays available (also when the run was opened from Run a workflow, which sits in
        // front of it); the trace always uses its frozen snapshot.
        m_pages->setCurrentWidget(m_workspace);
    } else if (!m_preview->live() && !graphId.isEmpty() && !m_preview->blueprint(graphId).isEmpty()) {
        openBlueprint(graphId);
        m_target->setCurrentIndex(qMax(0, m_target->findData(run["target"].toString())));
        m_scenario->setCurrentIndex(qMax(0, m_scenario->findData(run["scenario"].toString())));
        m_input->setPlainText(run["input"].toString());
    } else if (m_preview->live() && !findById(m_preview->saved(), graphId).isEmpty()) {
        // Open the run's workflow first, so the project, its tabs and the page all name the same one.
        const auto nav = ++m_navigation;
        m_preview->getBlueprint(graphId, false, [self = QPointer(this), nav, id, run](const QJsonObject &graph, const QString &error) {
            if (!self || nav != self->m_navigation) return;
            if (error.isEmpty()) self->showBlueprint(graph);
            else self->m_graph = {};
            self->showRunPage(id, run);
        });
        return;
    }
    if (m_graph["id"] != graphId || graphId.isEmpty()) m_graph = {};
    showRunPage(id, run);
}

void BlueprintPanel::showRunPage(const QString &id, const QJsonObject &run) {
    if (m_graph.isEmpty()) {
        const auto graphId = run["blueprintId"].toString();
        if (m_fullscreenDialog) m_fullscreenDialog->reject();
        m_bar->setBlueprint(run["name"].toString(), m_preview->live() || graphId.isEmpty()
            ? "Inspect the run and its recorded steps." : "This run was recorded before its blueprint was deleted.",
            false, !m_preview->live());
        m_bar->setEditable(false);
        m_runSetup->hide();
        m_pages->setCurrentWidget(m_workspace);
        syncProject();
    }
    showView(BlueprintTopBar::View::TestCases);
    m_runId = id;
    m_canGoBack = run["source"].toString() == "Local chat";
    refreshBar();
    m_comparison = false;
    refreshRun();
    m_traceScroll->verticalScrollBar()->setValue(0);
}

void BlueprintPanel::refreshRun() {
    auto *focus = QApplication::focusWidget();
    const auto focusedStep = focus ? focus->property("blueprintStep").toString() : QString{};
    const auto focusedApproval = focus ? focus->property("approvalFocus").toString() : QString{};
    clear(m_trace);
    const auto run = m_preview->run(m_runId);
    auto *head = new QHBoxLayout;
    head->setContentsMargins(0, 3, 3, 3);
    head->setSpacing(8);
    head->addWidget(label(run["target"].toString().isEmpty() ? "Run details" : "Node test", "blueprintInspectorTitle"));
    head->addStretch();
    if (!run.isEmpty()) {
        head->addWidget(statusLabel(run["status"].toString()));
        if (running(run)) {
            auto *cancel = action("Cancel run");
            cancel->setEnabled(!m_preview->live() || m_preview->connected());
            connect(cancel, &Button::clicked, this, [this] { m_preview->cancel(m_runId); });
            head->addWidget(cancel);
        }
    }
    m_trace->addLayout(head);
    m_trace->addSpacing(4);
    if (run.isEmpty()) {
        m_trace->addSpacing(14);
        m_trace->addWidget(wrapped("Run a blueprint or test a node to see its steps here."));
        m_trace->addStretch();
        return;
    }

    const auto steps = run["steps"].toArray();
    const auto state = run["status"].toString();
    const auto decision = run["decision"].toObject();
    const auto decisions = decisionsFor(run);
    const auto runError = run["error"].toString();
    // A step error is shown on its step; repeat it here only when no step carries it.
    const bool stepError = std::any_of(steps.begin(), steps.end(), [](const auto &value) {
        return !value.toObject()["error"].toString().isEmpty();
    });
    if (!runError.isEmpty() && !stepError) m_trace->addWidget(wrapped(runError, "blueprintError"));
    const auto actionError = run["actionError"].toString();
    if (!actionError.isEmpty()) m_trace->addWidget(wrapped(actionError, "blueprintError"));
    if (m_traceId != m_runId || m_traceStatus != state) {
        if (m_traceId != m_runId) {
            m_expanded.clear();
            m_baseline = {};
        }
        for (const auto &value : steps) {
            const auto step = value.toObject();
            const auto status = step["status"].toString();
            if (status == "failed" || status == "waiting" || status == "denied" || status == "expired")
                m_expanded.insert(step["id"].toString(), true);
        }
        m_traceId = m_runId;
        m_traceStatus = state;
    }
    int completed = 0;
    QJsonObject priceOutput;
    for (const auto &value : steps) {
        const auto step = value.toObject();
        completed += step["status"].toString() == "passed";
        if (BlueprintPreview::operationId(step) == "pricing") priceOutput = step["output"].toObject();
    }
    const auto elapsed = run.contains("ended") ? BlueprintPreview::duration(run["ended"].toInteger() - run["created"].toInteger())
                                               : QString("In progress");
    auto source = run["source"].toString();
    if (source == "Local chat") source = run["toolChat"].toBool() ? "Tool mode" : "Conversation";
    const auto revision = run["revision"].toInt() > 0 ? QString(" · Rev %1").arg(run["revision"].toInt()) : QString{};
    auto *summary = new QHBoxLayout;
    summary->setContentsMargins(0, 2, 0, 2);
    summary->setSpacing(6);
    for (const auto &fact : {elapsed, QString("%1 / %2 steps").arg(completed).arg(steps.size()), source + revision}) {
        auto *chip = label(fact, "blueprintMetaChip");
        chip->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        summary->addWidget(chip);
    }
    summary->addStretch(1);
    const auto fixtures = m_preview->fixtures();
    const auto sample = findById(fixtures["samples"].toArray(), run["sampleId"].toString());
    const auto baseline = fixtures["baseline"].toObject();
    const auto baseResult = baseline["outputs"].toObject().value(run["sampleId"].toString()).toObject();
    const bool compare = state == "passed" && !baseResult.isEmpty() && !priceOutput.isEmpty() && decision.isEmpty()
        && run["target"].toString().isEmpty() && sampleText(sample) == run["input"].toString();
    if (compare) {
        auto *button = action(m_comparison ? "Close comparison" : "Compare baseline", false, true);
        summary->addWidget(button);
        connect(button, &Button::clicked, this, [this] { m_comparison = !m_comparison; refreshRun(); });
    }
    if (m_preview->live() && state == "passed" && run["details"].toBool() && !run["toolChat"].toBool()) {
        QJsonArray candidates;
        for (const auto &value : m_preview->runs(run["blueprintId"].toString())) {
            const auto item = value.toObject();
            if (item["id"] != run["id"] && item["status"] == "passed" && item["target"] == run["target"])
                candidates.append(item);
        }
        if (!candidates.isEmpty()) {
            auto *button = action(m_baseline.isEmpty() ? "Compare runs" : "Close comparison", false, true);
            summary->addWidget(button);
            connect(button, &Button::clicked, this, [this, candidates] {
                if (!m_baseline.isEmpty()) { m_baseline = {}; refreshRun(); return; }
                SettingsDetailDialog dialog(this);
                dialog.setWindowTitle("Choose a comparison run");
                auto *body = new QVBoxLayout(&dialog);
                titleBar(body, dialog.windowTitle());
                auto *picker = new ComboBox;
                for (const auto &value : candidates) {
                    const auto item = value.toObject();
                    const auto date = QDateTime::fromMSecsSinceEpoch(item["created"].toInteger()).toString("d MMM, h:mm:ss AP");
                    const auto rev = item["revision"].toInt();
                    picker->addItem(date + (rev ? QString(" · Rev %1").arg(rev) : " · Draft node"), item["id"].toString());
                }
                Surface::field(body, "Completed run", picker);
                auto *buttons = dialogButtons(&dialog, body, "Compare");
                connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
                dialog.resize(430, dialog.sizeHint().height());
                if (dialog.exec() != QDialog::Accepted) return;
                const auto current = m_runId;
                m_preview->loadRun(picker->currentData().toString(), [self = QPointer(this), current](const auto &record, const auto &error) {
                    if (!self || self->m_runId != current) return;
                    if (!error.isEmpty()) { Ui::showNotice(self, "Compare runs", error); return; }
                    self->m_baseline = record;
                    self->refreshRun();
                });
            });
        }
    }
    m_trace->addLayout(summary);
    auto *runId = wrapped("Run ID  " + m_runId, "blueprintRunId");
    runId->setAccessibleName("Run ID: " + m_runId);
    runId->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    m_trace->addWidget(runId);
    if (!m_baseline.isEmpty()) {
        m_trace->addSpacing(10);
        m_trace->addWidget(label("Run comparison", "blueprintSection"));
        m_trace->addWidget(wrapped(run["supplied"] == m_baseline["supplied"] ? "Same input values" : "Different input values"));
        auto *comparison = new QHBoxLayout;
        auto *current = new QVBoxLayout;
        auto *baseline = new QVBoxLayout;
        fillCode(current, "Current · " + elapsed, run["result"]);
        fillCode(baseline, "Comparison · " + BlueprintPreview::duration(
            m_baseline["ended"].toInteger() - m_baseline["created"].toInteger()), m_baseline["result"]);
        comparison->addLayout(current, 1);
        comparison->addLayout(baseline, 1);
        m_trace->addLayout(comparison);
    } else if (m_preview->live() && state == "passed" && run["details"].toBool()) {
        auto *result = new QVBoxLayout;
        fillCode(result, "Result", run["result"]);
        m_trace->addLayout(result);
    }
    if (compare && m_comparison) {
        m_trace->addSpacing(14);
        m_trace->addWidget(label("Baseline comparison", "blueprintSection"));
        m_trace->addWidget(wrapped("Same sample input · fixture results"));
        auto *comparison = new QHBoxLayout;
        auto *workflow = new QVBoxLayout;
        auto *baselineBody = new QVBoxLayout;
        const QString observedTotal = QString("$%1 · %2").arg(priceOutput["total"].toDouble(), 0, 'f', 2).arg(elapsed);
        const QString baselineTotal = QString("$%1 · %2").arg(baseResult["total"].toDouble(), 0, 'f', 2)
            .arg(BlueprintPreview::duration(baseline["duration"].toInteger()));
        fillCode(workflow, run["name"].toString() + "\n" + observedTotal, priceOutput);
        fillCode(baselineBody, baseline["name"].toString() + "\n" + baselineTotal, baseResult);
        comparison->addLayout(workflow, 1);
        comparison->addLayout(baselineBody, 1);
        m_trace->addLayout(comparison);
    }

    m_trace->addSpacing(10);
    for (const auto &value : steps) {
        const auto step = value.toObject();
        const auto id = step["id"].toString();
        const auto status = step["status"].toString();
        const auto name = step["name"].toString();
        // Each step is a rounded card: its header row, any error, and the input and output when open.
        auto *card = new QFrame;
        card->setObjectName("blueprintStepCard");
        auto *cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(0, 0, 0, 0);
        cardLayout->setSpacing(0);
        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 12, 0);
        row->setSpacing(8);
        auto *button = new QPushButton(literalButtonText(name));
        button->setObjectName("blueprintStep");
        button->setProperty("blueprintStep", id);
        button->setAccessibleName(BlueprintPreview::statusLabel(status) + " · " + name);
        button->setIcon(Theme::coloredIcon(statusIcon(status), statusTone(status), 17));
        button->setCheckable(true);
        button->setChecked(m_expanded.value(id));
        row->addWidget(button, 1);
        const auto counts = step["progress"].toObject();
        if (counts.contains("total"))
            row->addWidget(label(QString("Item %1 of %2").arg(counts["done"].toInt()).arg(counts["total"].toInt()),
                                 "cardMeta"));
        row->addWidget(label(BlueprintPreview::duration(step["duration"].toInteger(-1)), "blueprintCode"));
        auto *arrow = label(button->isChecked() ? "⌄" : "›", "cardMeta");
        arrow->setFixedWidth(12);  // the two arrows differ in width, which would shift the time beside them
        arrow->setAlignment(Qt::AlignCenter);
        row->addWidget(arrow);
        cardLayout->addLayout(row);
        if (step.contains("error")) {
            auto *error = wrapped(step["error"].toString(), "blueprintStepError");
            cardLayout->addWidget(error);
        }
        // How the step ended, when it was not simply passed or failed.
        QString note;
        if (step["diverted"].isString()) note = "Took the failure path · " + step["diverted"].toString();
        else if (status == "skipped" && run["status"] == "passed") note = "Skipped · not on the path taken";
        else if (status == "passed" && step["attempts"].toInt() > 0)
            note = QString("Passed after %1 %2").arg(step["attempts"].toInt()).arg(step["attempts"].toInt() == 1 ? "retry" : "retries");
        else if (status == "failed" && step["attempts"].toInt() > 1)
            note = QString("Failed after %1 attempts").arg(step["attempts"].toInt());
        if (!note.isEmpty()) {
            auto *line = wrapped(note, step["diverted"].isString() ? "blueprintWarning" : "cardMeta");
            line->setContentsMargins(12, 0, 12, 6);
            cardLayout->addWidget(line);
        }
        auto *info = new QWidget;
        info->setObjectName("blueprintStepDetail");
        auto *details = new QVBoxLayout(info);
        details->setContentsMargins(12, 4, 12, 12);
        for (const auto &value : decisions) {
            const auto item = value.toObject();
            if (item["stepId"] == step["id"]) details->addWidget(approvalView(m_preview, run, item));
        }
        addWorkflowTrace(details, step);
        auto *io = new QHBoxLayout;
        auto *input = new QVBoxLayout;
        auto *output = new QVBoxLayout;
        fillCode(input, "Input", step["inputs"]);
        const auto outPorts = step["out"].toArray();
        const auto outputTitle = step.contains("operation") && !outPorts.isEmpty()
            ? "Output · " + m_preview->portLabel(outPorts.first().toObject()) : QString("Output");
        const auto produced = step["output"];
        const bool empty = produced.isUndefined() || produced.isNull()
            || (produced.isObject() && produced.toObject().isEmpty());
        if (empty && status != "passed") {
            auto *block = new QFrame;
            block->setObjectName("blueprintCodeBlock");
            auto *inner = new QVBoxLayout(block);
            inner->setContentsMargins(10, 8, 10, 10);
            inner->setSpacing(4);
            inner->addWidget(label(outputTitle, "blueprintCodeCaption"));
            inner->addWidget(wrapped(status == "skipped" || status == "pending" ? "Not run"
                                     : "No output because the step did not finish.", "cardMeta"));
            inner->addStretch();
            output->addWidget(block, 1);
        } else {
            fillCode(output, outputTitle, produced);
        }
        io->setSpacing(8);
        io->addLayout(input, 1);
        io->addLayout(output, 1);
        details->addLayout(io);
        cardLayout->addWidget(info);
        // While a card is taller than its content for a moment (just after closing), keep the header at the top.
        cardLayout->addStretch();
        info->setVisible(button->isChecked());
        m_trace->addWidget(card);
        m_trace->addSpacing(6);
        connect(button, &QPushButton::toggled, info, [this, info, arrow, id](bool expanded) {
            m_expanded.insert(id, expanded);
            // Otherwise the steps flash squeezed into, or spread over, the page's old height.
            Ui::holdPaint(m_traceScroll);
            info->setVisible(expanded);
            arrow->setText(expanded ? "⌄" : "›");
            // Lay the trace out now rather than on the next queued pass, which a busy machine can paint before.
            if (auto *content = m_traceScroll->widget(); content && content->layout()) content->layout()->activate();
        });
        if (id == focusedStep) button->setFocus();
    }
    if (!focusedApproval.isEmpty())
        for (auto *button : m_trace->parentWidget()->findChildren<Button *>())
            if (button->isVisible() && button->property("approvalFocus").toString() == focusedApproval) button->setFocus();
    m_trace->addStretch();
}

void BlueprintPanel::refreshHistory() {
    clear(m_history);
    const auto runs = m_preview->runs(m_graph["id"].toString());
    auto *head = new QHBoxLayout;
    head->setContentsMargins(0, 3, 0, 0);
    head->addWidget(label(m_preview->live() ? "Recent run history" : "Run history", "blueprintInspectorTitle"));
    head->addStretch();
    if (!runs.isEmpty()) head->addWidget(label(QString(runs.size() == 1 ? "1 run" : "%1 runs").arg(runs.size()), "cardMeta"));
    m_history->addLayout(head);
    m_history->addSpacing(10);
    if (runs.isEmpty()) {
        auto *empty = wrapped("Start a run to see it in this history.", "blueprintDetailsEmpty");
        empty->setAlignment(Qt::AlignCenter);
        m_history->addWidget(empty);
        m_history->addStretch();
        return;
    }
    // Fixed columns keep status, source, duration and time aligned down the list.
    const QList<QPair<QString, int>> columns{{"Status", 112}, {"Source", 92}, {"Time", 60}, {"Started", 112}};
    auto *header = new QHBoxLayout;
    header->setContentsMargins(52, 0, 12, 4);
    header->setSpacing(16);
    header->addWidget(label("Run", "blueprintColumnHeader"), 1);
    for (const auto &[name, width] : columns) {
        auto *cell = label(name, "blueprintColumnHeader");
        cell->setFixedWidth(width);
        if (name == "Time") cell->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        header->addWidget(cell);
    }
    {
        // Room for each row's Inspect button, so the headings line up with their columns.
        Button probe(literalButtonText("Inspect"));
        probe.setFlat(true);
        probe.ensurePolished();
        header->addSpacing(probe.sizeHint().width());
    }
    m_history->addLayout(header);
    for (const auto &value : runs) {
        const auto run = value.toObject();
        const auto id = run["id"].toString();
        const auto status = run["status"].toString();
        auto *card = new QFrame;
        card->setObjectName("blueprintHistoryRow");
        auto *row = new QHBoxLayout(card);
        row->setContentsMargins(12, 9, 10, 9);
        row->setSpacing(16);
        auto *mark = label({}, "blueprintStatusMark");
        mark->setProperty("tone", status == "passed" ? "ok" : status == "failed" || status == "denied" ? "err"
                                  : status == "waiting" || status == "expired" ? "warn" : "idle");
        mark->setFixedSize(28, 28);
        mark->setAlignment(Qt::AlignCenter);
        mark->setPixmap(Theme::coloredIcon(statusIcon(status), statusTone(status), 15).pixmap(15, 15));
        row->addWidget(mark);
        row->setSpacing(12);
        auto *title = new QVBoxLayout;
        title->setSpacing(1);
        title->addWidget(label(run["target"].toString().isEmpty() ? "Full blueprint" : "Node test", "blueprintHistoryTitle"));
        const auto rev = run["revision"].toInt();
        auto *meta = label((rev ? QString("Revision %1").arg(rev) : QString("Draft node")) + " · " + id.left(8), "blueprintRunId");
        meta->setToolTip("Run ID " + id);
        title->addWidget(meta);
        row->addLayout(title, 1);
        row->addSpacing(4);
        const auto column = [row](QWidget *cell, int width) {
            auto *box = new QWidget;
            box->setFixedWidth(width);
            auto *inner = new QHBoxLayout(box);
            inner->setContentsMargins(0, 0, 0, 0);
            inner->addWidget(cell);
            inner->addStretch();
            row->addWidget(box);
        };
        column(statusLabel(status), columns[0].second);
        auto *sourceLabel = label(runSource(run), "cardMeta");
        sourceLabel->setFixedWidth(columns[1].second);
        row->addWidget(sourceLabel);
        auto *elapsed = label(run.contains("ended")
            ? BlueprintPreview::duration(run["ended"].toInteger() - run["created"].toInteger()) : "—", "blueprintCode");
        elapsed->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        elapsed->setFixedWidth(columns[2].second);
        row->addWidget(elapsed);
        auto *when = label(runTime(run), "cardMeta");
        when->setFixedWidth(columns[3].second);
        row->addWidget(when);
        auto *open = action("Inspect", false, true);
        open->setMinimumWidth(open->sizeHint().width());
        row->addWidget(open);
        connect(open, &Button::clicked, this, [this, id] { openRun(id); });
        m_history->addWidget(card);
        m_history->addSpacing(6);
    }
    m_history->addStretch();
}
