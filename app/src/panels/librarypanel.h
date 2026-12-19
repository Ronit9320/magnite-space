#pragma once

#include "panels/activityentry.h"
#include "panels/basepanel.h"
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>

class BackendClient;
class BusyMessage;
class Button;
class DeviceFilesView;
class ModelsPanel;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QTreeWidget;
class QVBoxLayout;

// Models › Library: a section list (Models, Adapters, Datasets, Knowledge, From other tools) on the
// left, the section's items in one list, and the selected item's details and actions on the right.
// Models come from ModelsPanel (kept hidden: it owns /models, load, import and delete); adapters,
// datasets and knowledge sources are read and changed here; "From other tools" is the device scan
// that a DeviceFilesView owns.
class LibraryPanel : public BasePanel {
    Q_OBJECT
public:
    // Section keys, in the order they are listed.
    static const QStringList &sectionKeys();

    explicit LibraryPanel(ModelsPanel *models, QWidget *parent = nullptr);
    ~LibraryPanel() override;
    void setBackendClient(BackendClient *client);

    // Opens a section ("models", "adapters", "datasets", "knowledge", "other") and selects the item
    // with this id, now or as soon as the section's list has it.
    void showSection(const QString &section, const QString &id = {});
    QString currentSection() const { return m_section; }
    QString revealedId() const { return m_reveal.value(m_section); }
    QString selectedId() const;

    void refresh();                                   // every section
    void refreshSection(const QString &section);
    // Replaces a section's items (what its backend list returned). Public for the checks.
    void setSectionData(const QString &section, const QJsonArray &items);
    // The model loaded for Chat (empty: none); its row shows Loaded and Unload.
    void setLoadedModel(const QString &id);
    // Knowledge: index these files, one at a time, with "Indexing <file>…" while each runs.
    void addKnowledgeFiles(const QStringList &paths);

    void recordActivity(const QString &name, const QString &action, const QString &status,
                        const QString &detail = {});
    // The newest `limit` entries of that record, newest first (Home's Recent activity).
    QList<ActivityEntry> recentActivity(int limit) const;

signals:
    void organizationChanged();                       // the stored record changed (pins, activity)
    void openModelRequested(const QString &repo);     // a model's or base model's Discover page
    void runDetailsRequested(const QString &jobId);
    void unloadRequested();
    void adapterActivated();                          // the active adapter changed
    void adapterActivity(const QString &name, const QString &action, const QString &status);
    void newRunRequested(const QString &datasetId);
    void importDatasetRequested();
    void datasetSetupRequested(const QString &path);
    void datasetsChanged();
    void knowledgeChanged();

protected:
    void changeEvent(QEvent *event) override;

private:
    struct Row {
        QString id, key;          // key: the stored pin key ("model:<id>")
        QString name, line, c2, c3, c4, status, tone;   // tone: ok | warn | error | ""
        QStringList chips;
        QString primary, secondary;
        QList<QPair<QString, QString>> facts;
        QString note, path;
        bool removable = false;
        QJsonObject data;
    };
    QList<Row> rowsFor(const QString &section) const;
    Row modelRow(const QJsonObject &model) const;
    Row adapterRow(const QJsonObject &adapter) const;
    Row datasetRow(const QJsonObject &dataset) const;
    Row knowledgeRow(const QJsonObject &document) const;
    void renderList();
    void renderDetail();
    void renderSections();
    void fitSections();
    void act(const QString &action);
    void setStatus(const QString &text, const QString &tone = {});
    void save();
    void refreshStorage();
    void togglePinned(const QString &key);
    bool pinned(const QString &key) const;
    void activateAdapter(const QString &id, bool activate);
    void deleteAdapter(const QJsonObject &adapter);
    void exportAdapter(const QString &id);
    void importAdapter();
    void deleteDataset(const QJsonObject &dataset);
    void previewDataset(const QString &id);
    void deleteKnowledge(const QJsonObject &document, bool reindex);
    void indexNext();
    void loadActiveAdapter();
    const Row *selectedRow() const;

    ModelsPanel *m_models;
    DeviceFilesView *m_scan;
    QPointer<BackendClient> m_client;
    QListWidget *m_sections;
    QLabel *m_storage;
    QLabel *m_title;
    QLabel *m_hint;
    QLineEdit *m_search;
    Button *m_action;
    QLabel *m_statusLine;
    BusyMessage *m_busy;
    QTreeWidget *m_list;
    QLabel *m_empty;
    QWidget *m_detail;
    QWidget *m_detailScroll;
    QLabel *m_detailName;
    QLabel *m_detailLine;
    QHBoxLayout *m_chips;
    Button *m_primary;
    Button *m_secondary;
    Button *m_pin;
    Button *m_delete;
    Button *m_findBase;
    Button *m_export;
    Button *m_discoverLink;
    QGridLayout *m_facts;
    QLabel *m_note;
    QString m_section = "models";
    QHash<QString, QJsonArray> m_data;
    QHash<QString, QString> m_reveal;
    QHash<QString, QString> m_selected;
    QHash<QString, QString> m_previews;     // dataset id -> first rows text
    QString m_loadedModel;
    QString m_activeAdapter;
    QString m_embeddingModel;
    QStringList m_indexQueue;
    bool m_indexing = false;
    QJsonObject m_organization;   // the stored "library/organization" record, kept whole
};
