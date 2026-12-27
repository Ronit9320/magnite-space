#pragma once

#include "widgets/settingswindow.h"

#include <QHash>
#include <QJsonObject>
#include <QPointer>

class QComboBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QTimer;
class QVBoxLayout;
class TrainingPanel;

// The New run sheet (Task 6.2): base model, dataset (+ Import… through the shared import dialog), method,
// adapter name, the hyperparameters, a measured memory and time estimate (/training/estimate), presets, Start.
// It edits a draft of the panel's recipe; Start and Save preset… write the draft back to the panel's editors.
class NewRunDialog : public SettingsDetailDialog {
    Q_OBJECT
public:
    explicit NewRunDialog(TrainingPanel *panel);

    // Rebuilds the sheet from the panel's recipe and shows it (raises it when already open).
    void openSheet();
    void closeSheet();
    bool isConfiguring() const { return m_configuring; }
    QWidget *editor(const QString &key) const { return m_editors.value(key); }

    // The draft in the preset format (TrainingPanel::settingsJson keys), and back.
    QJsonObject recipe() const;
    void populate(const QJsonObject &recipe);
    // Presets are the same JSON files as before the redesign. Both report a failure through *error.
    bool savePreset(const QString &path, QString *error = nullptr);
    bool loadPreset(const QString &path, QString *error = nullptr);

    // The panel's lists changed: a draft dataset that is gone is cleared and said so.
    void clearStaleDataset();
    bool staleCheckPending() const { return m_staleCheckPending; }
    void requestDatasetPreview();
    // Shows the panel's feedback in the sheet and keeps Start in step with the panel.
    void showFeedback(const QString &text, const QString &tone, bool feedback);
    void fit();
    void updateStartState();

private:
    void build();
    bool validate();
    void queueEstimate();
    void requestEstimate();
    void reportPreset(const QString &text, const QString &tone, QString *error);

    TrainingPanel *m_panel = nullptr;
    QVBoxLayout *m_layout = nullptr;
    QHash<QString, QWidget *> m_editors;
    QPointer<QLabel> m_status;
    QPointer<QWidget> m_gpuRow;         // "Set up GPU training", while training would use the processor
    QPointer<QLabel> m_estimate;        // memory needed: "x – y of z" or why there is no number
    QPointer<QLabel> m_estimateNote;    // what to change when it does not fit, and that it is advisory
    QPointer<QLabel> m_time;            // estimated time
    QPointer<QLabel> m_timeNote;        // where the time comes from
    QPointer<QProgressBar> m_memoryBar; // the high estimate against the memory available, measured
    QPointer<QPushButton> m_start;
    QTimer *m_estimateTimer = nullptr;
    int m_estimateGeneration = 0;
    int m_previewGeneration = 0;
    bool m_configuring = false;
    bool m_staleCheckPending = false;   // the sheet opened before the dataset list arrived
};
