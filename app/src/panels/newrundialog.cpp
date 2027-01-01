#include "panels/newrundialog.h"

#include "backend_client.h"
#include "dataset_downloads.h"
#include "linkedlabel.h"
#include "panels/trainingpanel.h"
#include "widgets/tabwidget.h"
#include "textformat.h"
#include "theme.h"
#include "trainingduration.h"
#include "trainingformat.h"
#include "widgets/uikit.h"
#include "widgets/button.h"
#include "widgets/combobox.h"
#include "widgets/progressbar.h"
#include "widgets/spinbox.h"

#include <QAbstractSpinBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

NewRunDialog::NewRunDialog(TrainingPanel *panel) : SettingsDetailDialog(panel), m_panel(panel) {
    setObjectName("trainingNewRun");
    setWindowTitle("New training run");
    setModal(true);
    resize(720, 700);
    // A dropped dataset file opens its import (the panel's filter handles it).
    setAcceptDrops(true);
    installEventFilter(panel);
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(12, 12, 12, 12);
    m_estimateTimer = new QTimer(this);
    m_estimateTimer->setSingleShot(true);
    m_estimateTimer->setInterval(300);
    connect(m_estimateTimer, &QTimer::timeout, this, &NewRunDialog::requestEstimate);
    connect(this, &QDialog::finished, this, &NewRunDialog::closeSheet);
}

void NewRunDialog::openSheet() {
    if (m_configuring) { raise(); return; }
    m_configuring = true;
    ++m_estimateGeneration;
    build();
    clearStaleDataset();
    requestDatasetPreview();
    m_panel->wireScrolling(this);
    fit();
    show(); raise(); activateWindow();
    if (auto *name = m_editors.value("adapterName")) name->setFocus();
    queueEstimate();
}

void NewRunDialog::closeSheet() {
    if (!m_configuring) return;
    m_configuring = false;
    ++m_estimateGeneration;
    m_estimateTimer->stop();
    hide();
}

void NewRunDialog::build() {
    const auto *screen = this->screen();
    const QSize available = screen ? screen->availableGeometry().size() : QSize(1024, 768);
    const bool shortScreen = available.height() < 600;
    // A narrow screen (high DPI on a small display) stacks the inputs and halves the settings grids.
    const bool narrow = available.width() < 640;
    const int inputColumns = narrow ? 1 : 2, settingColumns = narrow ? 2 : 4;
    // G5: header | body | footer, split by edge-to-edge dividers; each band insets its own content.
    const int pad = shortScreen ? 14 : 24;
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_editors.clear();
    while (auto *item = m_layout->takeAt(0)) { if (item->widget()) delete item->widget(); delete item; }

    auto *container = new QWidget(this);
    auto *shell = new QVBoxLayout(container);
    shell->setContentsMargins(0, 0, 0, 0);
    shell->setSpacing(0);
    const auto band = [&](int top, int bottom) {
        auto *box = new QVBoxLayout();
        box->setContentsMargins(pad, top, pad, bottom);
        box->setSpacing(shortScreen ? 10 : 14);
        return box;
    };
    auto *scroll = new QScrollArea(container);
    scroll->setObjectName("trainingDialogScroll");
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setMinimumHeight(shortScreen ? 32 : 180);
    auto *body = new QWidget(scroll);
    auto *form = new QVBoxLayout(body);
    form->setContentsMargins(4, 2, 12, 8);
    form->setSpacing(16);
    auto text = [body](const QString &value, const char *name) {
        auto *label = new QLabel(value, body);
        label->setObjectName(name);
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
        return label;
    };

    auto *heading = new QHBoxLayout();
    auto *title = text("New training run", "trainingDialogTitle");
    title->setProperty("windowDragRegion", true);
    heading->addWidget(title, 1);
    heading->addWidget(Ui::dialogCloseButton(this, container), 0, Qt::AlignVCenter);
    auto *headerBand = band(shortScreen ? 10 : 16, shortScreen ? 10 : 14);
    headerBand->addLayout(heading);
    shell->addLayout(headerBand);
    shell->addWidget(UiKit::hairline(Qt::Horizontal, container));

    // Each field: a caption above its editor, in a grid cell.
    // The index-th field of a grid with that many columns; a spacer row separates rows of fields.
    auto place = [text](QGridLayout *grid, int index, int columns, const QString &title, QWidget *editor) {
        auto *caption = text(title, "trainingMicro");
        caption->setBuddy(editor);
        editor->setAccessibleName(title);
        const int row = index / columns * 3, col = index % columns;
        grid->addWidget(caption, row, col);
        grid->addWidget(editor, row + 1, col);
        if (row > 0) grid->setRowMinimumHeight(row - 1, 9);
        grid->setColumnStretch(col, 1);
    };
    auto combo = [this, body](const QString &key, QComboBox *source) {
        auto *editor = new ComboBox(body);
        editor->setModel(source->model());
        editor->setPlaceholderText(source->placeholderText());
        editor->setMinimumContentsLength(5);
        editor->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        editor->setCurrentIndex(source->currentIndex());
        editor->setObjectName("trainingDraft_" + key);
        editor->setProperty("fitPopupToRows", true);   // long model names stay whole in the list
        m_editors[key] = editor;
        return editor;
    };
    auto integer = [this, body](const QString &key, QSpinBox *source) {
        auto *editor = new SpinBox(body);
        editor->setRange(source->minimum(), source->maximum());
        editor->setValue(source->value());
        editor->setObjectName("trainingDraft_" + key);
        m_editors[key] = editor;
        return editor;
    };
    auto decimal = [this, body](const QString &key, QDoubleSpinBox *source) {
        auto *editor = new DoubleSpinBox(body);
        editor->setDecimals(source->decimals());
        editor->setRange(source->minimum(), source->maximum());
        editor->setSingleStep(source->singleStep());
        editor->setSuffix(source->suffix());
        editor->setValue(source->value());
        editor->setObjectName("trainingDraft_" + key);
        m_editors[key] = editor;
        return editor;
    };

    // Inputs: base model and dataset, then method and adapter name.
    auto *inputs = new QGridLayout();
    inputs->setHorizontalSpacing(16);
    inputs->setVerticalSpacing(7);
    auto *model = combo("baseModel", m_panel->m_modelCombo);
    place(inputs, 0, inputColumns, "Base model", model);
    auto *dataset = combo("dataset", m_panel->m_datasetCombo);
    auto *datasetRow = new QWidget(body);
    auto *datasetBox = new QHBoxLayout(datasetRow);
    datasetBox->setContentsMargins(0, 0, 0, 0);
    datasetBox->setSpacing(8);
    datasetBox->addWidget(dataset, 1);
    // Import… is the shared dataset import (file, Hugging Face, pasted text); datasets are managed in Library.
    auto *import = new Button("Import…", datasetRow);
    import->setObjectName("trainingDraftImportMenu");
    import->setToolTip("Add a dataset from a file, Hugging Face or pasted text");
    auto *sources = new QMenu(import);
    sources->setObjectName("trainingDraftImportSources");
    auto *fromFile = sources->addAction("From file…");
    fromFile->setObjectName("trainingDraftImport");
    fromFile->setToolTip("Import JSONL, JSON, CSV, Parquet or plain text");
    auto *fromHub = sources->addAction("From Hugging Face…");
    fromHub->setObjectName("trainingDraftHub");
    auto *fromPaste = sources->addAction("Paste text…");
    fromPaste->setObjectName("trainingDraftPaste");
    connect(import, &QPushButton::clicked, this, [import, sources] { sources->popup(import->mapToGlobal(QPoint(0, import->height() + 4))); });
    connect(fromFile, &QAction::triggered, m_panel, &TrainingPanel::onBrowseDataset);
    connect(fromHub, &QAction::triggered, m_panel, [this] { m_panel->openDatasetImport(1); });
    connect(fromPaste, &QAction::triggered, m_panel, [this] { m_panel->openDatasetImport(2); });
    if (narrow) datasetBox->setDirection(QBoxLayout::TopToBottom);
    datasetBox->addWidget(import, 0, narrow ? Qt::AlignLeft : Qt::Alignment());
    place(inputs, 1, inputColumns, "Dataset", datasetRow);
    dataset->setAccessibleName("Dataset");
    // Method (NR4): a LoRA | QLoRA segmented control. The (hidden) combo stays the draft's value, so presets,
    // Weight precision and the recipe keep working through it.
    auto *method = combo("method", m_panel->findChild<QComboBox *>("trainingMethod"));
    method->hide();
    auto *methodTabs = new SegmentedTabBar(body);
    methodTabs->setObjectName("trainingDraftMethodTabs");
    methodTabs->setExpanding(true);
    methodTabs->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    methodTabs->addTab("LoRA");
    methodTabs->addTab("QLoRA (4-bit)");
    methodTabs->setTabEnabled(1, m_panel->m_quantizationAvailable);
    methodTabs->setTabToolTip(1, m_panel->m_quantizationAvailable ? "Trains on 4-bit weights: less memory, a little slower" : m_panel->m_quantizationDetail);
    methodTabs->setCurrentIndex(qBound(0, method->currentIndex(), 1));
    connect(methodTabs, &QTabBar::currentChanged, method, [method](int index) { if (method->currentIndex() != index) method->setCurrentIndex(index); });
    connect(method, &QComboBox::currentIndexChanged, methodTabs, [methodTabs](int index) {
        if (index >= 0 && index <= 1 && methodTabs->currentIndex() != index) methodTabs->setCurrentIndex(index);
    });
    place(inputs, 2, inputColumns, "Method", methodTabs);
    method->setAccessibleName("Method");
    QStringList runNames;
    for (const auto &value : m_panel->m_jobs) runNames << value.toObject()["name"].toString().trimmed();
    // A new run starts with a name no earlier run has; typing an existing one is flagged, not blocked.
    auto *name = new QLineEdit(TrainingFormat::uniqueRunName(m_panel->m_adapterNameEdit->text(), runNames), body);
    name->setObjectName("trainingDraft_adapterName");
    name->setPlaceholderText("Auto-named when empty");
    name->setMaxLength(160);
    m_editors["adapterName"] = name;
    place(inputs, 3, inputColumns, "Adapter name", name);
    form->addLayout(inputs);
    auto *nameNote = text({}, "trainingDraftNameNote");
    nameNote->hide();
    form->addWidget(nameNote);
    auto checkName = [name, nameNote, runNames] {
        const auto typed = name->text().trimmed();
        nameNote->setText(QString("A run named “%1” already exists. Both keep their own results, but they will be hard to tell apart.").arg(typed));
        nameNote->setVisible(!typed.isEmpty() && runNames.contains(typed));
    };
    connect(name, &QLineEdit::textChanged, nameNote, checkName);
    checkName();
    auto *folder = new Button("Model folder…", body);
    folder->setObjectName("trainingDraftFolder");
    folder->setToolTip("Train a model saved in a folder on this computer");
    connect(folder, &QPushButton::clicked, m_panel, &TrainingPanel::onBrowseBaseModel);
    // What the chosen dataset holds (kind, rows, two samples, warnings), or how to add one.
    auto *datasetCard = new QFrame(body);
    datasetCard->setObjectName("trainingDatasetCard");
    auto *card = new QVBoxLayout(datasetCard);
    card->setContentsMargins(0, 0, 0, 0);
    card->setSpacing(5);
    auto *datasetEmpty = text("No dataset chosen. Use Import… to add one from a file, Hugging Face or pasted text; you can also drop a file here.", "trainingDatasetEmpty");
    card->addWidget(datasetEmpty);
    auto *preview = text({}, "trainingDatasetPreview");
    preview->hide();
    card->addWidget(preview);
    auto *warnings = text({}, "trainingDatasetWarnings");
    warnings->hide();
    card->addWidget(warnings);
    form->addWidget(datasetCard);
    connect(dataset, &QComboBox::currentTextChanged, this, &NewRunDialog::requestDatasetPreview);

    // Hyperparameters: four to a row, as in the mockup; the rest under Advanced settings.
    auto *fields = new QGridLayout();
    fields->setHorizontalSpacing(12);
    fields->setVerticalSpacing(7);
    // NR5: the mockup's names.
    place(fields, 0, settingColumns, "Rank", integer("rank", m_panel->m_rankSpin));
    place(fields, 1, settingColumns, "Alpha", integer("alpha", m_panel->m_alphaSpin));
    place(fields, 2, settingColumns, "Learning rate", decimal("learningRate", m_panel->m_lrSpin));
    place(fields, 3, settingColumns, "Epochs", integer("epochs", m_panel->m_epochsSpin));
    place(fields, 4, settingColumns, "Batch size", integer("batchSize", m_panel->m_batchSpin));
    place(fields, 5, settingColumns, "Sequence length", integer("maxLength", m_panel->m_maxLengthSpin));
    place(fields, 6, settingColumns, "Validation", decimal("validationSplit", m_panel->m_validationSpin));
    place(fields, 7, settingColumns, "Dropout", decimal("dropout", m_panel->m_dropoutSpin));
    for (const auto &key : {"rank", "alpha", "learningRate", "epochs", "batchSize", "maxLength", "validationSplit", "dropout"}) {
        m_editors.value(key)->setMinimumWidth(0);
        m_editors.value(key)->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    }
    form->addLayout(fields);
    auto *advancedToggle = new Button("Advanced settings ▾", body);
    advancedToggle->setObjectName("trainingDraftAdvanced");
    advancedToggle->setCheckable(true);
    advancedToggle->setFlat(true);
    form->addWidget(advancedToggle, 0, Qt::AlignLeft);
    auto *advanced = new QWidget(body);
    auto *advancedGrid = new QGridLayout(advanced);
    advancedGrid->setContentsMargins(0, 0, 0, 0);
    advancedGrid->setHorizontalSpacing(12);
    advancedGrid->setVerticalSpacing(7);
    auto *precision = combo("quantization", m_panel->m_quantCombo);
    place(advancedGrid, 0, inputColumns, "Target modules", combo("targetModules", m_panel->m_targetModules));
    place(advancedGrid, 1, inputColumns, "Weight precision", precision);
    place(advancedGrid, 2, inputColumns, "Warmup ratio", decimal("warmup", m_panel->m_warmupSpin));
    place(advancedGrid, 3, inputColumns, "Seed", integer("seed", m_panel->m_seedSpin));
    // A model saved in a folder on this computer (not in the mockup's main form): under Advanced.
    advancedGrid->addWidget(folder, 6, 0, 1, inputColumns, Qt::AlignLeft);
    precision->setEnabled(m_panel->m_quantizationAvailable);
    precision->setToolTip(m_panel->m_quantizationDetail);
    connect(method, &QComboBox::currentIndexChanged, this, [this, precision](int value) {
        const QSignalBlocker blocker(precision);
        if (value == 0) precision->setCurrentIndex(0);
        else if (value == 1 && precision->currentIndex() == 0) precision->setCurrentIndex(1);
        queueEstimate();
    });
    connect(precision, &QComboBox::currentIndexChanged, this, [this, method, methodTabs](int value) {
        const QSignalBlocker blocker(method);
        method->setCurrentIndex(value == 0 ? 0 : 1);
        methodTabs->setCurrentIndex(value == 0 ? 0 : 1);
        methodTabs->setTabText(1, value == 2 ? "QLoRA (8-bit)" : "QLoRA (4-bit)");
        queueEstimate();
    });
    form->addWidget(advanced);
    advanced->hide();
    connect(advancedToggle, &QPushButton::toggled, advanced, &QWidget::setVisible);
    connect(advancedToggle, &QPushButton::toggled, this, [this] { QTimer::singleShot(0, this, &NewRunDialog::fit); });

    // Estimate (NR6): a bordered card. Left: "Memory needed  7.8 of 12 GB", a bar coloured by how well it fits, and a
    // note. A divider. Right: "Estimated time", the time large, and where it comes from.
    auto *estimate = new QFrame(body);
    estimate->setObjectName("trainingDialogEstimate");
    estimate->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);   // its content's height; spare room stays below
    auto *estimateBox = new QHBoxLayout(estimate);
    estimateBox->setContentsMargins(16, 14, 16, 14);
    estimateBox->setSpacing(16);
    if (narrow) estimateBox->setDirection(QBoxLayout::TopToBottom);
    auto *memoryColumn = new QVBoxLayout();
    memoryColumn->setSpacing(7);
    auto *memoryRow = new QHBoxLayout();
    memoryRow->addWidget(text("Memory needed", "trainingEstimateLabel"));
    memoryRow->addStretch(1);
    m_estimate = text("Calculating resources for this recipe…", "trainingEstimateValue");
    m_estimate->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    memoryRow->addWidget(m_estimate, 3);
    memoryColumn->addLayout(memoryRow);
    m_memoryBar = new ProgressBar(estimate);
    m_memoryBar->setObjectName("trainingEstimateMemory");
    m_memoryBar->setRange(0, 100);
    m_memoryBar->setTextVisible(false);
    m_memoryBar->setFixedHeight(6);
    m_memoryBar->setProperty("raisedTrack", true);
    m_memoryBar->hide();
    memoryColumn->addWidget(m_memoryBar);
    m_estimateNote = text({}, "trainingEstimateNote");
    m_estimateNote->hide();
    memoryColumn->addWidget(m_estimateNote);
    estimateBox->addLayout(memoryColumn, 3);
    estimateBox->addWidget(UiKit::hairline(narrow ? Qt::Horizontal : Qt::Vertical, estimate));
    auto *timeColumn = new QVBoxLayout();
    timeColumn->setSpacing(4);
    timeColumn->addWidget(text("Estimated time", "trainingEstimateLabel"));
    m_time = text("—", "trainingEstimateTime");
    timeColumn->addWidget(m_time);
    m_timeNote = text({}, "trainingEstimateNote");
    m_timeNote->setObjectName("trainingEstimateTimeNote");
    timeColumn->addWidget(m_timeNote);
    estimateBox->addLayout(timeColumn, 2);
    form->addWidget(estimate);
    form->addStretch(1);
    scroll->setWidget(body);
    auto *bodyBand = band(shortScreen ? 8 : 14, shortScreen ? 6 : 10);
    bodyBand->setContentsMargins(pad - 4, shortScreen ? 8 : 14, pad - 12, shortScreen ? 6 : 10);   // the form keeps 4px / 12px of its own
    bodyBand->addWidget(scroll, 1);
    shell->addLayout(bodyBand, 1);
    shell->addWidget(UiKit::hairline(Qt::Horizontal, container));
    auto *footerBand = band(shortScreen ? 10 : 14, shortScreen ? 10 : 16);
    shell->addLayout(footerBand);

    m_status = text(m_panel->m_jobId.isEmpty() ? "" : "A run is active. You can save this recipe as a preset while it finishes.", "trainingDialogStatus");
    // Outside the scrolled form, so it is seen before Start.
    m_gpuRow = new QWidget(container);
    m_gpuRow->setObjectName("trainingGpuSetup");
    auto *gpuRow = new QHBoxLayout(m_gpuRow);
    gpuRow->setContentsMargins(4, 0, 12, 0);   // in line with the form
    gpuRow->setSpacing(10);
    gpuRow->addWidget(text("Training will use the processor, which is much slower.", "trainingEstimateNote"), 1);
    auto *gpuSetup = new Button("Set up GPU training", m_gpuRow);
    gpuSetup->setObjectName("secondaryBtn");
    gpuRow->addWidget(gpuSetup);
    connect(gpuSetup, &QPushButton::clicked, m_panel, &TrainingPanel::gpuSetupRequested);
    bodyBand->addWidget(m_gpuRow);
    bodyBand->addWidget(m_status);
    auto *buttons = new QHBoxLayout();
    auto *load = new Button("Load preset…", container);
    load->setObjectName("trainingLoadPreset");
    auto *save = new Button("Save preset…", container);
    save->setObjectName("trainingDraftSave");
    auto *cancel = new Button("Cancel", container);
    cancel->setObjectName("trainingDraftCancel");
    m_start = new Button("Start training", container);
    m_start->setObjectName("primaryBtn");
    m_start->setProperty("dialogStart", true);
    m_start->setProperty("primary", true);
    m_start->setToolTip("Start local training · Ctrl+Enter");
    // Presets on the left, Cancel and Start on the right; on a narrow screen the presets get their own row.
    auto *presets = narrow ? new QHBoxLayout() : buttons;
    presets->addWidget(load);
    presets->addWidget(save);
    presets->addStretch();
    if (narrow) footerBand->addLayout(presets);
    if (narrow) buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(m_start);
    footerBand->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(load, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, "Load training preset", QString(), "JSON (*.json)");
        if (path.isEmpty()) return;
        loadPreset(path);
    });
    connect(save, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getSaveFileName(this, "Save training preset", QString(), "JSON (*.json)");
        if (path.isEmpty()) return;
        savePreset(path);
    });
    connect(m_start, &QPushButton::clicked, this, [this] {
        if (!m_panel->m_trainingReady) {
            emit m_panel->runtimeSetupRequested();
            return;
        }
        if (!validate()) return;
        for (auto *editor : std::as_const(m_editors)) if (auto *spin = qobject_cast<QAbstractSpinBox *>(editor)) spin->interpretText();
        m_panel->applySettingsJson(QString::fromUtf8(QJsonDocument(recipe()).toJson()));
        m_panel->onStart();
        updateStartState();
    });
    auto *shortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), container);
    shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(shortcut, &QShortcut::activated, m_start, &QPushButton::click);
    for (auto *button : container->findChildren<QPushButton *>()) { button->setAutoDefault(false); button->setDefault(false); }
    for (auto *editor : std::as_const(m_editors)) {
        if (auto *box = qobject_cast<QComboBox *>(editor)) connect(box, &QComboBox::currentTextChanged, this, &NewRunDialog::queueEstimate);
        if (auto *spin = qobject_cast<QSpinBox *>(editor)) connect(spin, &QSpinBox::valueChanged, this, &NewRunDialog::queueEstimate);
        if (auto *spin = qobject_cast<QDoubleSpinBox *>(editor)) connect(spin, &QDoubleSpinBox::valueChanged, this, &NewRunDialog::queueEstimate);
    }
    for (auto *box : {model, dataset}) connect(box, &QComboBox::currentTextChanged, this, &NewRunDialog::updateStartState);
    m_layout->addWidget(container);
    setMaximumSize(qMax(360, available.width() - 40), qMax(360, available.height() - 60));
    resize(qMin(720, available.width() - 40), qMin(720, available.height() - 60));
    updateStartState();
}

void NewRunDialog::updateStartState() {
    if (m_gpuRow) m_gpuRow->setVisible(m_panel->m_trainingReady && m_panel->m_gpuSetupAvailable);
    if (!m_start) return;
    m_start->setText(m_panel->m_trainingReady ? "Start training" : "Set up training");
    if (!m_panel->m_trainingReady) {
        m_start->setEnabled(true);
        m_start->setToolTip("Review optional packages before starting a run.");
        return;
    }
    // Start waits for a base model and a dataset, and for no other run to be starting or training.
    auto *model = qobject_cast<QComboBox *>(m_editors.value("baseModel"));
    auto *dataset = qobject_cast<QComboBox *>(m_editors.value("dataset"));
    const bool chosen = model && dataset && !model->currentText().trimmed().isEmpty() && !dataset->currentText().trimmed().isEmpty();
    m_start->setEnabled(chosen && m_panel->m_startButton->isEnabled());
    m_start->setToolTip(!chosen ? "Choose a base model and a dataset first"
                        : m_panel->m_startButton->isEnabled() ? "Start local training · Ctrl+Enter"
                                                              : "Another run is starting or training");
}

void NewRunDialog::showFeedback(const QString &text, const QString &tone, bool feedback) {
    if (!m_configuring || !m_status) return;
    if (feedback) { m_status->setText(text); TrainingPanel::applyStatusTone(m_status, tone); }
    updateStartState();
}

void NewRunDialog::requestDatasetPreview() {
    auto *dataset = m_configuring ? qobject_cast<QComboBox *>(m_editors.value("dataset")) : nullptr;
    auto *preview = findChild<QLabel *>("trainingDatasetPreview");
    auto *warnings = findChild<QLabel *>("trainingDatasetWarnings");
    auto *empty = findChild<QLabel *>("trainingDatasetEmpty");
    if (!dataset || !preview) return;
    const int generation = ++m_previewGeneration;
    auto *panelDatasets = m_panel->m_datasetCombo;
    const int index = panelDatasets->findText(dataset->currentText().trimmed());
    auto *client = m_panel->m_client;
    if (index < 0 || dataset->currentText().trimmed().isEmpty() || !client || !client->isReady()) {
        preview->hide();
        if (warnings) warnings->hide();
        if (empty) empty->show();
        QTimer::singleShot(0, this, &NewRunDialog::fit);
        return;
    }
    if (empty) empty->hide();
    const QString id = panelDatasets->itemData(index).toString();
    client->get("/datasets/" + id + "/preview?limit=2", [this, generation, id](int status, const QJsonDocument &doc) {
        auto *preview = findChild<QLabel *>("trainingDatasetPreview");
        auto *warnings = findChild<QLabel *>("trainingDatasetWarnings");
        if (!m_configuring || generation != m_previewGeneration || !preview) return;
        preview->setVisible(status == 200 && doc.isObject());
        if (preview->isVisibleTo(this)) {
            QString summary = TrainingFormat::datasetPreviewText(doc.object());
            for (const auto &value : std::as_const(m_panel->m_datasets)) {
                const auto record = value.toObject();
                if (record["id"].toString() != id) continue;
                const double kb = record["size_kb"].toDouble();
                const auto source = record["source"].toString();
                QStringList facts;
                if (kb > 0) facts << QLocale().formattedDataSize(qint64(kb * 1024), 1, QLocale::DataSizeTraditionalFormat);
                if (const auto repo = DatasetDownloads::hubRepo(source); !repo.isEmpty()) facts << "from Hugging Face " + repo;
                if (Linked::isLinked(record)) facts << Linked::label(record);
                if (!facts.isEmpty()) summary.replace(summary.indexOf('\n') < 0 ? summary.size() : summary.indexOf('\n'), 0, " · " + facts.join(" · "));
                break;
            }
            preview->setText(summary);
        }
        QStringList notes;
        for (const auto &value : doc.object()["warnings"].toArray()) notes << "⚠ " + value.toString();
        if (warnings) {
            warnings->setText(notes.join("\n"));
            warnings->setVisible(preview->isVisibleTo(this) && !notes.isEmpty());
        }
        QTimer::singleShot(0, this, &NewRunDialog::fit);
    });
}

void NewRunDialog::clearStaleDataset() {
    auto *dataset = m_configuring ? qobject_cast<QComboBox *>(m_editors.value("dataset")) : nullptr;
    m_staleCheckPending = dataset && !m_panel->m_datasetsKnown;
    if (!dataset || !m_panel->m_datasetsKnown || !m_status) return;
    const auto stale = m_panel->m_wantedDataset;
    m_panel->m_wantedDataset.clear();
    if (stale.isEmpty() || TrainingPanel::selectRecipeValue(dataset, stale, false)) return;
    m_status->setText(QString("“%1” is no longer an imported dataset, so it was cleared. Choose one, or use Import… to add it again.").arg(stale));
    TrainingPanel::applyStatusTone(m_status, "warn");
}

void NewRunDialog::fit() {
    auto *scroll = findChild<QScrollArea *>("trainingDialogScroll");
    if (!scroll || !scroll->widget()) return;
    // Within the app window (and the screen), like the Hub's utility dialogs.
    const auto *screen = this->screen();
    const int room = qMin(m_panel->window()->height(), screen ? screen->availableGeometry().height() : 768) - 60;
    fitToContent(scroll, width(), qMax(360, room));
    // Still taller than the dialog: keep a quiet handle on the bar so the content below the fold is announced.
    // Tied to the scroll area: reopening the sheet rebuilds it before this runs.
    QTimer::singleShot(0, scroll, [scroll] {
        auto *bar = scroll->verticalScrollBar();
        const bool overflow = bar->maximum() > 0;
        if (bar->property("scrollHint").toBool() == overflow) return;
        bar->setProperty("scrollHint", overflow);
        bar->style()->unpolish(bar);
        bar->style()->polish(bar);
        bar->update();
    });
}

QJsonObject NewRunDialog::recipe() const {
    auto preset = QJsonDocument::fromJson(m_panel->settingsJson().toUtf8()).object();
    for (auto it = m_editors.begin(); it != m_editors.end(); ++it) {
        if (it.key() == "method") continue;
        if (auto *edit = qobject_cast<QLineEdit *>(it.value())) preset[it.key()] = edit->text().trimmed();
        else if (auto *combo = qobject_cast<QComboBox *>(it.value())) preset[it.key()] = combo->currentText().trimmed();
        else if (auto *spin = qobject_cast<QSpinBox *>(it.value())) preset[it.key()] = spin->value();
        else if (auto *spin = qobject_cast<QDoubleSpinBox *>(it.value())) preset[it.key()] = spin->value();
    }
    preset["qlora"] = preset["quantization"].toString() != "None";
    return preset;
}

void NewRunDialog::populate(const QJsonObject &recipe) {
    for (auto it = m_editors.begin(); it != m_editors.end(); ++it) {
        if (!recipe.contains(it.key())) continue;
        const QSignalBlocker blocker(it.value());
        const auto value = recipe[it.key()];
        if (auto *edit = qobject_cast<QLineEdit *>(it.value())) edit->setText(value.toString());
        else if (auto *combo = qobject_cast<QComboBox *>(it.value())) {
            if (it.key() == "baseModel" || it.key() == "dataset") TrainingPanel::selectRecipeValue(combo, value.toString(), it.key() == "baseModel");
            else { combo->setCurrentText(value.toString()); if (combo->lineEdit()) combo->lineEdit()->setCursorPosition(0); }
        }
        else if (auto *spin = qobject_cast<QSpinBox *>(it.value())) spin->setValue(value.toInt());
        else if (auto *spin = qobject_cast<QDoubleSpinBox *>(it.value())) spin->setValue(value.toDouble());
    }
    if (auto *quantization = qobject_cast<QComboBox *>(m_editors.value("quantization")))
        if (auto *method = qobject_cast<QComboBox *>(m_editors.value("method"))) method->setCurrentIndex(quantization->currentIndex() == 0 ? 0 : 1);
    updateStartState();
    requestDatasetPreview();
    queueEstimate();
}

// The sheet says how a preset went (when it is open); callers also get the message through *error.
void NewRunDialog::reportPreset(const QString &text, const QString &tone, QString *error) {
    if (error && tone == "error") *error = text;
    if (m_status) { m_status->setText(text); TrainingPanel::applyStatusTone(m_status, tone); }
}

bool NewRunDialog::savePreset(const QString &path, QString *error) {
    for (auto *editor : std::as_const(m_editors)) if (auto *spin = qobject_cast<QAbstractSpinBox *>(editor)) spin->interpretText();
    // The same compact JSON object the panel has always saved (TrainingPanel::settingsJson keys).
    const auto data = QJsonDocument(recipe()).toJson(QJsonDocument::Compact);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        reportPreset("Could not save the training preset.", "error", error);
        return false;
    }
    reportPreset("Training preset saved.", "ok", error);
    return true;
}

bool NewRunDialog::loadPreset(const QString &path, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) {
        reportPreset("Could not read the training preset.", "error", error);
        return false;
    }
    const auto document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) {
        reportPreset("Training preset must be a JSON object.", "error", error);
        return false;
    }
    auto preset = document.object();
    // Presets saved before Weight precision existed say only "qlora".
    if (!preset.contains("quantization") && preset.contains("qlora")) preset["quantization"] = preset["qlora"].toBool() ? "4-bit (NF4)" : "None";
    populate(preset);
    reportPreset("Training preset loaded.", "ok", error);
    return true;
}

bool NewRunDialog::validate() {
    for (auto *editor : std::as_const(m_editors)) if (auto *spin = qobject_cast<QAbstractSpinBox *>(editor)) spin->interpretText();
    auto invalid = [this](const QString &key, const QString &message) {
        auto *editor = m_editors.value(key);
        editor->setProperty("invalid", true);
        editor->style()->unpolish(editor);
        editor->style()->polish(editor);
        editor->setFocus();
        m_status->setText(message);
        TrainingPanel::applyStatusTone(m_status, "error");
        if (auto *scroll = findChild<QScrollArea *>("trainingDialogScroll")) scroll->ensureWidgetVisible(editor, 0, 16);
        return false;
    };
    const auto draft = recipe();
    if (draft["baseModel"].toString().isEmpty()) return invalid("baseModel", "Choose a base model or enter its model ID.");
    if (const auto reason = TrainingPanel::untrainable(m_panel->m_modelCombo, draft["baseModel"].toString()); !reason.isEmpty())
        return invalid("baseModel", reason);
    if (m_panel->m_datasetCombo->findText(draft["dataset"].toString()) < 0)
        return invalid("dataset", "Choose an imported dataset, or use Import… to add one.");
    if (!m_panel->m_quantizationAvailable && draft["quantization"].toString() != "None")
        return invalid("quantization", m_panel->m_quantizationDetail);
    return true;
}

void NewRunDialog::queueEstimate() {
    if (!m_configuring || !m_estimate) return;
    ++m_estimateGeneration;
    m_estimate->setText("Calculating…");
    if (m_status && m_status->property("state") == "error") {
        m_status->setText(m_panel->m_jobId.isEmpty() ? "" : "A run is active. You can save this recipe as a preset while it finishes.");
        TrainingPanel::applyStatusTone(m_status, {});
    }
    for (auto *editor : std::as_const(m_editors)) if (editor->property("invalid").toBool()) {
        editor->setProperty("invalid", false);
        editor->style()->unpolish(editor);
        editor->style()->polish(editor);
    }
    m_estimateTimer->start();
}

void NewRunDialog::requestEstimate() {
    if (!m_configuring || !m_estimate) return;
    auto setEstimate = [this](const QString &memory, const QString &note, int percent, const QString &time, const QString &timeNote = QString()) {
        m_estimate->setText(memory);
        m_estimateNote->setText(note);
        m_estimateNote->setVisible(!note.isEmpty());
        m_memoryBar->setVisible(percent >= 0);
        if (percent >= 0) m_memoryBar->setValue(qMin(100, percent));
        // Green while it fits with room, amber when tight, red past what is available.
        const QString tone = percent < 0 ? QString() : percent > 100 ? "error" : percent > 85 ? "warn" : "ok";
        if (m_memoryBar->property("tone").toString() != tone) { m_memoryBar->setProperty("tone", tone); m_memoryBar->update(); }
        m_time->setText(time);
        m_timeNote->setText(timeNote);
        m_timeNote->setVisible(!timeNote.isEmpty());
    };
    const auto draft = recipe();
    const auto base = draft["baseModel"].toString(), dataset = draft["dataset"].toString();
    auto *models = m_panel->m_modelCombo;
    auto *datasets = m_panel->m_datasetCombo;
    const int mi = models->findText(base), di = datasets->findText(dataset);
    if (base.isEmpty() || di < 0) { setEstimate("Choose a model and a dataset", {}, -1, "—"); return; }
    auto *client = m_panel->m_client;
    if (!client || !client->isReady()) { setEstimate("Not connected", "Connect to the local backend to estimate resources.", -1, "—"); return; }
    const auto precision = draft["quantization"].toString();
    const QJsonObject body{{"base_model", mi >= 0 ? models->itemData(mi).toString() : base}, {"dataset_id", datasets->itemData(di).toString()},
        {"rank", draft["rank"]}, {"epochs", draft["epochs"]}, {"batch_size", draft["batchSize"]}, {"max_length", draft["maxLength"]},
        {"target_modules", draft["targetModules"]}, {"quantization", precision.startsWith("4-bit") ? "4bit" : precision.startsWith("8-bit") ? "8bit" : "none"},
        {"validation_split", draft["validationSplit"].toDouble() / 100}};
    const int generation = m_estimateGeneration;
    const auto advice = TrainingFormat::memoryAdvice(draft["batchSize"].toInt(), draft["maxLength"].toInt(), draft["rank"].toInt(),
                                                     m_panel->m_quantizationAvailable, precision != "None");
    client->post("/training/estimate", body, [this, generation, advice, setEstimate](int status, const QJsonDocument &doc) {
        if (!m_configuring || generation != m_estimateGeneration || !m_estimate) return;
        if (status != 200 || !doc.isObject()) {
            setEstimate("Unavailable", "Resource estimate unavailable. Change a setting to retry. Training can still be started.", -1, "—");
            return;
        }
        const auto estimate = doc.object();
        const auto memory = estimate["memory"].toObject();
        const double low = estimate["memory_low_bytes"].toDouble(), high = estimate["memory_high_bytes"].toDouble();
        const double available = memory["available_bytes"].toDouble();
        // "7.8 of 12 GB" (the app's one memory reading); the range and the memory kind are in the tooltip.
        QString needed = high > 0 ? TrainingFormat::memoryRange(low, high) : QString("Unknown for this model");
        if (high > 0 && available > 0) needed = memoryUse(high, available);
        const int percent = high > 0 && available > 0 ? qRound(high / available * 100) : -1;
        QString note = available > 0 && high > available ? advice + "\n" : QString();
        note += "Advisory estimate; actual usage depends on the training workload.";
        // Time only from a matching earlier run on this computer; the backend gives no number otherwise.
        const auto fast = estimate["duration_low_seconds"], slow = estimate["duration_high_seconds"];
        const bool timed = fast.isDouble() && slow.isDouble();
        const QString quick = timed ? TrainingTime::duration(fast.toDouble()) : QString(), slowest = timed ? TrainingTime::duration(slow.toDouble()) : QString();
        const QString time = timed ? "≈ " + (quick == slowest ? quick : quick + " – " + slowest) : QString("—");
        setEstimate(needed, note, percent, time, timed ? "from a matching earlier run" : "Measured after a matching run");
        m_estimate->setToolTip((high > 0 ? "Estimate " + TrainingFormat::memoryRange(low, high) + (available > 0 ? " of " + formatBytes(static_cast<qint64>(available)) + " " + memory["kind"].toString() + " available" : QString()) + "\n" : QString())
                               + estimate["assumptions"].toString() + "\n" + estimate["detail"].toString());
        m_time->setToolTip(fast.isDouble() ? "From a finished run with the same model and settings on this computer."
                                           : "Time is estimated from a finished run with the same model, batch, sequence length, precision, rank and target modules.");
        QTimer::singleShot(0, this, &NewRunDialog::fit);   // the estimate (and any warning) may need more room
    });
}
