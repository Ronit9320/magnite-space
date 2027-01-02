#pragma once

#include "panels/basepanel.h"
#include "widgets/chathistorylist.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QHash>
#include <QSet>

class SegmentedTabBar;
class QStackedWidget;
class QBoxLayout;
class TrainingChart;
class QListWidget;
class QComboBox;
class QMenu;
class QAction;
class QLineEdit;
class QSpinBox;
class QDoubleSpinBox;
class QCheckBox;
class QPushButton;
class QLabel;
class QPlainTextEdit;
class QTimer;
class QProgressBar;
class QScrollArea;
class BackendClient;
class QTableWidget;
class QVBoxLayout;
class QDialog;
class NewRunDialog;
class QFrame;
class UtilizationMeter;
class DatasetDownloads;
class BusyMessage;

// Training: the runs list, the selected run (readings, charts, event log) and an inspector with its
// configuration and this computer's readings. New run opens the run dialog; Compare runs shows two
// runs side by side. Talks to the backend training/datasets API and polls the live job.
class TrainingPanel : public BasePanel {
    Q_OBJECT
    friend class NewRunDialog;   // the New run sheet edits a draft of this panel's recipe editors

public:
    // True while a status poll awaits its answer; a new poll is ignored meanwhile (tests wait on this).
    bool pollPending() const { return m_pollPending; }
    explicit TrainingPanel(QWidget *parent = nullptr);

    void setBackendClient(BackendClient *client);
    // GPU PyTorch can be installed on this computer and is not: New training run says so.
    void setGpuSetupAvailable(bool available);
    // Shares the app-wide Hugging Face dataset downloads; until then the panel uses its own.
    void setDatasetDownloads(DatasetDownloads *downloads);
    DatasetDownloads *datasetDownloads() const { return m_datasetDownloads; }
    // Opens the dataset import dialog: 0 a file (empty path: choose one), 1 Hugging Face (a repo, or
    // popular datasets), 2 pasted text. Over the run popup while it is open.
    void openDatasetImport(int source, const QString &argument = {});

    QString settingsJson() const override;
    void applySettingsJson(const QString &json) override;

    // Renders one /training/telemetry payload; also the seam the UI checks drive with fixtures.
    void applyTelemetry(const QJsonObject &data);
    // Home's "New training run": the same dialog as the panel's own New run button.
    void openNewRun() { openRunDialog(); }
    // Library's "New run with this": the same dialog with that dataset chosen.
    void openNewRunWith(const QString &datasetId);
    // The New run sheet (preset round trips and checks drive it directly).
    NewRunDialog *newRunDialog() const { return m_runDialog; }
    // Selects that run in the list and shows it (Home, Library, status bar, search, Recents). A run not
    // listed yet is selected when the list arrives; one that is gone says so.
    void showRun(const QString &id);
    // The run last asked for with showRun (window wiring checks read it).
    QString requestedRunId() const { return m_requestedRun; }
    // Runs for the sidebar's Recents: live ones, then recent ones (kind "run").
    QList<RecentItem> recentRuns() const;
    // The run on screen; empty with none, and in Compare.
    QString shownRun() const;
    QString computeText(const QString &key) const;
    int litUtilizationSegments() const;

signals:
    void runtimeSetupRequested();
    void gpuSetupRequested();
    void trainingCompleted();
    void runFinished(bool success);
    // "Try in Chat" on a finished run with a saved adapter.
    void adapterTryRequested(const QString &adapterId, const QString &name);
    // The run this panel follows: each status poll while it runs, and once when it ends.
    void activeJobProgress(const QJsonObject &job);
    void activeJobEnded(const QString &jobId);
    // The run list changed (Recents follows it through recentRuns()).
    void runsChanged();
    // Another run (or none, as in Compare) is on screen.
    void shownRunChanged();

public slots:
    // Re-syncs the base-model and dataset lists from the backend.
    void refreshOptions();

protected:
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void onStart();
    void onStop();
    void onQuantizationToggled();
    void onBrowseBaseModel();
    void onBrowseDataset();
    void onPollStatus();

private:
    void setupUi();
    QWidget *buildRunsColumn();
    QWidget *buildRunView();
    QWidget *buildInspector();
    QWidget *buildComparison();
    QWidget *buildEmptyState();
    void buildRecipeEditors();
    void updateResponsiveLayout();
    // Which of the loading note, the empty state and the runs body is on screen.
    void updatePageState();
    void showComparison(bool open);
    void renderJob(const QJsonObject &job);
    void selectRun(const QString &id);
    void refreshRunList();
    void refreshTelemetry();
    void openRunDialog();
    // Compare runs: the two runs selected in the list, or the run on screen and a baseline to choose.
    void compareSelectedRuns();
    void updateCompareAction();
    // Selects a value in a recipe box (a model folder or saved id may become its own entry); shared with the sheet.
    static bool selectRecipeValue(QComboBox *combo, const QString &value, bool allowCustom);
    // Why a listed model cannot be trained ("" when it can, or is not listed).
    static QString untrainable(const QComboBox *combo, const QString &text);
    void refreshRunAppearance();
    void wireScrolling(QWidget *root);
    void recordJobEvents(const QJsonObject &job);
    void addRunEvent(const QString &message,const QString &level=QStringLiteral("info"),
                     const QString &jobId=QString(),const QString &key=QString(),const QString &timestamp=QString());
    void renderEventLog();
    void reportPollingStatus(const QString &message, const QString &tone = QString());
    void filterRuns();
    void reuseRun();
    void exportRun();
    // Delete run… in the ⋯ menu: asks, then DELETE /training/jobs/{id}; a finished run only.
    void deleteRun();
    void setRawMode(bool raw);
    void refreshJobs();
    void displayJob(const QJsonObject &job);
    void setupHyperparameters(QWidget *parent);
    void updateComparison();
    void refreshComparisonOptions();
    void refreshModels();
    void refreshDatasets(const QString &selectId = QString());
    // Asks the backend whether 4-bit/8-bit QLoRA can run here (not on macOS).
    void refreshCapabilities();
    void applyQuantizationAvailability();
    QString quantizationCode() const;
    void finishJob(const QString &message, const QString &color);
    // tone: "" neutral | "ok" | "error" | "warn" — drives #statusLabel state.
    void setStatus(const QString &text, const QString &tone = QString(), bool dialogFeedback = true);
    // The training job this device is running (or queued), when it can still be stopped.
    bool canStopActiveRun() const;
    // Run A of the comparison follows the run on screen, with the baseline it was last compared with.
    void followDisplayedRunInComparison();
    // Readable names for a run's stored model reference and dataset id (the ids go in tooltips).
    QString modelName(const QString &ref) const;
    QString datasetName(const QString &id) const;
    // Marks the loss-change note as an improvement ("good"), a regression ("bad") or neither ("").
    void setLossTrend(const QString &trend);
    // Clears the run view's readings (no run on screen).
    void clearRunView();
    // Header actions for the run on screen: Stop while it can be stopped, otherwise Use as next run.
    void updateRunActions();

    BackendClient *m_client = nullptr;
    DatasetDownloads *m_datasetDownloads = nullptr;
    QTimer *m_pollTimer = nullptr;
    QString m_jobId;          // the run this device is training (or queued)
    QString m_lastMessage;
    QString m_selectedRunId;  // the run on screen
    QString m_pendingRun;     // a run asked for from elsewhere, selected once the list has it
    QString m_requestedRun;   // the run showRun asked for, until the list has it
    QJsonObject m_displayedJob;
    QJsonArray m_jobs;
    QJsonArray m_models;
    QJsonArray m_datasets;
    bool m_jobsKnown = false;
    bool m_pollPending = false;
    int m_jobsRequest = 0;
    bool m_cancelPending = false;
    bool m_runHealthWarning = false;
    QString m_runHealthMessage;
    bool m_trainingReady = true;
    bool m_gpuSetupAvailable = false;
    bool m_quantizationAvailable = true;
    QString m_quantizationDetail;
    bool m_rawMode = false;
    bool m_wideLayout = true;
    QString m_lastRecents;
    QString m_lastShownRun;
    class PanelResizer *m_runsResizer=nullptr;
    void noteShownRun();

    // Page
    QWidget *m_header = nullptr;
    QLabel *m_pageHeading = nullptr;
    QPushButton *m_compareAction = nullptr;
    QPushButton *m_setupButton = nullptr;
    QPushButton *m_newRunButton = nullptr;
    QFrame *m_feedbackFrame = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_runHint = nullptr;
    BusyMessage *m_loading = nullptr;
    QWidget *m_emptyState = nullptr;
    QWidget *m_body = nullptr;
    QWidget *m_runsColumn = nullptr;
    QListWidget *m_runs = nullptr;
    QLineEdit *m_runSearch = nullptr;
    QLabel *m_noMatch = nullptr;
    QStackedWidget *m_center = nullptr;
    QScrollArea *m_runScroll = nullptr;
    QWidget *m_feedbackHolder = nullptr;
    QWidget *m_runView = nullptr;
    QVBoxLayout *m_runLayout = nullptr;
    QScrollArea *m_inspectorScroll = nullptr;
    QWidget *m_inspector = nullptr;
    QVBoxLayout *m_inspectorLayout = nullptr;

    // Run view
    QLabel *m_runName = nullptr;
    QLabel *m_badge = nullptr;
    QLabel *m_runMeta = nullptr;
    QPushButton *m_stopButton = nullptr;
    QPushButton *m_reuseButton = nullptr;
    QPushButton *m_tryAdapter = nullptr;
    QPushButton *m_runActions = nullptr;
    QMenu *m_runMenu = nullptr;
    QAction *m_rawAction = nullptr;
    QWidget *m_statsFrame = nullptr;
    QList<QLabel *> m_statNotes;
    QLabel *m_lossReading = nullptr;
    QLabel *m_lossTitle = nullptr;
    QLabel *m_validationReading = nullptr;
    QLabel *m_throughputReading = nullptr;
    QLabel *m_remainingReading = nullptr;
    QLabel *m_timeLabel = nullptr;
    QWidget *m_chartCard = nullptr;
    QWidget *m_chartTabs = nullptr;
    SegmentedTabBar *m_metricTabs = nullptr;
    QLabel *m_legend = nullptr;
    QCheckBox *m_smoothing = nullptr;
    QStackedWidget *m_chartStack = nullptr;
    TrainingChart *m_lossChart = nullptr;
    TrainingChart *m_lrChart = nullptr;
    TrainingChart *m_gradChart = nullptr;
    TrainingChart *m_throughputChart = nullptr;
    QLabel *m_stepLabel = nullptr;
    QLabel *m_epochLabel = nullptr;
    QProgressBar *m_progress = nullptr;
    QLabel *m_progressLabel = nullptr;   // hidden: the last state in words (checks read it)
    QPlainTextEdit *m_rawData = nullptr;
    QPlainTextEdit *m_log = nullptr;
    QPushButton *m_logFollow = nullptr;
    QAction *m_logCopy = nullptr;
    QLabel *m_logCount = nullptr;
    QLineEdit *m_logSearch = nullptr;
    QHash<QString,QJsonArray> m_jobEvents;
    QHash<QString,QSet<QString>> m_jobEventKeys;
    QString m_renderedLogJob;
    QString m_renderedLogText;
    bool m_batchEvents = false;
    bool m_renderingLog = false;
    bool m_appearanceRefreshPending = false;
    int m_previousLogScroll = 0;

    // Inspector
    QHash<QString,QLabel *> m_configValues;
    QHash<QString,QLabel *> m_computeValues;
    QWidget *m_computeCard = nullptr;
    UtilizationMeter *m_utilization = nullptr;
    QProgressBar *m_deviceMemory = nullptr;
    QTimer *m_telemetryTimer = nullptr;
    bool m_telemetryPending = false;

    // Comparison
    QWidget *m_comparisonPanel = nullptr;
    QComboBox *m_compareA = nullptr;
    QComboBox *m_compareB = nullptr;
    QTableWidget *m_comparisonTable = nullptr;
    QLabel *m_comparisonHint = nullptr;
    QLabel *m_compareSummary = nullptr;
    TrainingChart *m_compareLoss = nullptr;
    TrainingChart *m_compareRate = nullptr;
    TrainingChart *m_compareGradient = nullptr;

    // The next run's recipe: editors kept off screen (the run dialog copies them) and saved with the panel.
    QWidget *m_recipeHolder = nullptr;
    QWidget *m_hyperBox = nullptr;
    QComboBox *m_modelCombo = nullptr;
    QComboBox *m_datasetCombo = nullptr;
    QLineEdit *m_adapterNameEdit = nullptr;
    QComboBox *m_targetModules = nullptr;
    QSpinBox *m_rankSpin = nullptr;
    QSpinBox *m_alphaSpin = nullptr;
    QComboBox *m_quantCombo = nullptr;
    QSpinBox *m_epochsSpin = nullptr;
    QDoubleSpinBox *m_lrSpin = nullptr;
    QSpinBox *m_batchSpin = nullptr;
    QDoubleSpinBox *m_warmupSpin = nullptr;
    QSpinBox *m_seedSpin = nullptr;
    QSpinBox *m_maxLengthSpin = nullptr;
    QDoubleSpinBox *m_dropoutSpin = nullptr;
    QDoubleSpinBox *m_validationSpin = nullptr;
    QCheckBox *m_qloraCheck = nullptr;
    QPushButton *m_startButton = nullptr;
    bool m_datasetsKnown = false;
    QString m_wantedDataset;   // a saved dataset not (yet) in the list

    // The run dialog
    NewRunDialog *m_runDialog = nullptr;
};
