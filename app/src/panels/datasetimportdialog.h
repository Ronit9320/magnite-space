#pragma once

#include "widgets/settingswindow.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>

class BackendClient;
class Button;
class ComboBox;
class DatasetDownloads;
class ProgressBar;
class QButtonGroup;
class QCheckBox;
class QGridLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QScrollArea;
class QSpinBox;
class QTimer;
class QVBoxLayout;

// One place to add a training dataset: a local file, a Hugging Face dataset or pasted text.
// Files and Hub splits show their first rows, the columns they have and a mapping onto training
// samples (prompt/response, text or a chat column) with a live preview, a row cap and a name.
// A Hub download keeps running in DatasetDownloads when the dialog closes.
class DatasetImportDialog : public SettingsDetailDialog {
    Q_OBJECT
public:
    enum class Source { File, Hub, Paste };
    DatasetImportDialog(BackendClient *client, DatasetDownloads *downloads, QWidget *parent = nullptr);

    void openFile(const QString &path);          // inspects the file; an empty path opens the file picker
    void openHub(const QString &repo = {});      // popular datasets, or that repository's splits
    void openPaste();
    // A file the device scan found but could not read on its own: choose its columns, then link it
    // where it is (POST /storage/link) instead of importing a copy.
    void openLink(const QString &path);
    bool linkMode() const { return m_link; }
    Source source() const { return m_source; }

    // The text shown for a preview's samples: "“prompt” → “reply”" or "“text”" lines.
    static QString samplesText(const QJsonArray &samples);
    // The name a Hub split is saved as by default, as the backend names it.
    static QString defaultHubName(const QString &repo, const QString &config, const QString &split);
    // A file the import accepts, by its extension (.jsonl, .json, .csv, .parquet, .txt, …).
    static bool isDatasetFile(const QString &path);

signals:
    void imported(const QString &datasetId, const QString &name);

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void build();
    void setSource(Source source);
    void browse();
    void searchHub();
    void chooseRepo(const QString &repo);
    void schedulePreview();
    void loadPreview();
    void applyPreview(const QJsonObject &info);
    void updateMappingFields();
    void updateAction();
    QJsonObject mapping() const;
    void submit();
    void watchJob();
    void showStatus(const QString &text, const QString &state = {}, const QString &url = {});
    void setColumns(const QStringList &columns);
    void setSuggested(const QJsonObject &mapping);
    void setDefaultName(const QString &name);
    void refit();

    BackendClient *m_client = nullptr;
    QPointer<DatasetDownloads> m_downloads;
    Source m_source = Source::File;
    QScrollArea *m_scroll = nullptr;
    QLabel *m_title = nullptr;
    QButtonGroup *m_tabs = nullptr;
    QWidget *m_filePage = nullptr;
    QWidget *m_hubPage = nullptr;
    QWidget *m_pastePage = nullptr;
    QWidget *m_mappingSection = nullptr;
    QWidget *m_limitRow = nullptr;
    QLineEdit *m_path = nullptr;
    QLineEdit *m_hubSearch = nullptr;
    QListWidget *m_hubResults = nullptr;
    QWidget *m_searchBox = nullptr;   // search and results, while a dataset is being chosen
    QWidget *m_chosenBox = nullptr;   // the chosen dataset, with Change
    QLabel *m_hubRepo = nullptr;
    QLabel *m_hubRepoMeta = nullptr;
    QLabel *m_splitCaption = nullptr;
    ComboBox *m_split = nullptr;
    QPlainTextEdit *m_paste = nullptr;
    ComboBox *m_pasteFormat = nullptr;
    QLabel *m_detected = nullptr;
    ComboBox *m_kind = nullptr;
    QGridLayout *m_columnsGrid = nullptr;
    ComboBox *m_prompt = nullptr;
    ComboBox *m_response = nullptr;
    ComboBox *m_system = nullptr;
    ComboBox *m_text = nullptr;
    ComboBox *m_messages = nullptr;
    QLabel *m_preview = nullptr;
    QCheckBox *m_limit = nullptr;
    QSpinBox *m_maxRows = nullptr;
    QLineEdit *m_name = nullptr;
    QLabel *m_status = nullptr;
    Button *m_statusLink = nullptr;
    ProgressBar *m_progress = nullptr;
    Button *m_action = nullptr;
    Button *m_close = nullptr;
    QTimer *m_previewTimer = nullptr;

    QString m_repo;
    QString m_statusUrl;
    QString m_job;                // the Hub download this dialog started
    QStringList m_columns;
    QJsonObject m_info;           // the last preview: format, columns, needs_mapping, samples, error
    bool m_nameEdited = false;
    bool m_mappingChosen = false; // the person changed the mapping: a new preview keeps it
    bool m_busy = false;
    bool m_link = false;
    int m_previewGeneration = 0;
    int m_searchGeneration = 0;
};
