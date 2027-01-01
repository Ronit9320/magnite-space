#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QHash>
#include <QObject>
#include <QSet>
#include <functional>

class BackendClient;
class QComboBox;
class QJsonDocument;
class QNetworkReply;
class QTimer;

// Shared Blueprint state for the editor and chat. The fixture constructor is for design checks.
class BlueprintPreview : public QObject {
    Q_OBJECT
public:
    explicit BlueprintPreview(QObject *parent = nullptr, bool persist = true);
    BlueprintPreview(BackendClient &backend, QObject *parent);

    QJsonObject fixtures() const { return m_fixtures; }
    QJsonObject example() const;
    QJsonArray saved() const;
    QJsonArray nodeLibrary() const { return m_nodeLibrary; }
    bool saveNodeTemplate(const QString &name, QJsonObject node);
    bool removeNodeTemplate(const QString &id);
    QJsonObject operation(const QString &id) const;
    QString settingError(const QJsonObject &node) const;
    // Run command's words, split as the backend splits them; empty for an unmatched quote.
    static QStringList commandWords(const QString &command);
    QString portLabel(const QJsonObject &port) const;
    QString nodeKindLabel(const QString &id) const;
    bool usesOrderSample(const QJsonObject &blueprint, const QString &target = {}) const;
    static QString operationId(const QJsonObject &node);
    QJsonObject blueprint(const QString &id) const;
    bool saveBlueprint(const QJsonObject &blueprint);
    bool deleteBlueprint(const QString &id);
    QJsonArray compatibleAdapters(const QString &model, const QString &kind) const;
    QJsonObject run(const QString &id) const;
    QJsonArray runs(const QString &blueprintId) const;
    QJsonArray chatRuns() const;
    QString start(const QJsonObject &blueprint, const QString &input, const QString &target,
                  const QString &scenario, const QString &source, QString *error);
    void decide(const QString &id, bool approved, const QJsonObject &displayed = {});
    // Approve a replacement as an addition to the end of the file. Only a live service offers it.
    void addInstead(const QString &id, const QJsonObject &displayed);
    void cancel(const QString &id);

    using Result = std::function<void(const QJsonObject &, const QString &error)>;
    bool live() const { return m_backend != nullptr; }
    bool connected() const;
    QJsonArray published() const { return m_published; }
    QJsonArray recentRuns() const;
    QJsonArray datasets() const { return m_datasets; }
    // The Knowledge documents a search step can be limited to. Empty until documentsKnown().
    QJsonArray documents() const { return m_documents; }
    bool documentsKnown() const { return m_documentsKnown; }
    QString serviceError() const { return m_serviceError; }
    // Why the service last refused to list the projects, or empty.
    QString projectsError() const { return m_projectsError; }
    void refreshSaved();
    // Any Blueprint route; an array reply arrives as {"items": [...]}, an empty reply as {}.
    void api(const QString &method, const QString &path, const QJsonObject &body, Result done);
    void refreshOptions();
    void checkpoint(const QString &model, Result done);
    // Adds a file to Knowledge, or finds it there already. status is the HTTP status (0: no answer). The reply
    // can be aborted to cancel; null when there is no service.
    QNetworkReply *addDocument(const QString &path,
                               std::function<void(int status, const QJsonObject &document, const QString &error)> done);
    // What Knowledge is doing now (GET /rag/activity), while a document is being added.
    void knowledgeActivity(Result done);
    void getBlueprint(const QString &id, bool publishedOnly, Result done, qint64 revision = 0);
    void publish(const QJsonObject &graph, Result done);
    void removeBlueprint(const QString &id, Result done);
    void validateLive(const QJsonObject &graph, Result done);
    // folder: where the run works, when not in its project's folder.
    void runLive(const QJsonObject &graph, const QJsonValue &input, const QString &target,
                 const QString &folder, Result done);
    void runToolTask(const QJsonArray &messages, Result done);
    // POST /attachments/extract for a file attached in Tool mode. Fixture previews refuse with a 422.
    void extractAttachment(const QString &path, int reserve, std::function<void(int, const QJsonObject &)> done);
    void loadRun(const QString &id, Result done = {});
    void refreshHistory(const QString &id);
    void refreshActiveRuns();   // finds runs a schedule or folder watch started
    void toolCapability(Result done);
    // Projects group blueprints and give their runs a folder. Offline previews keep fixture projects in memory.
    void refreshProjects();
    // A project folder name from its name, as the service makes it: lowercase a-z0-9 runs joined by "-", 60 at most.
    static QString projectSlug(const QString &name);
    QJsonArray projects() const;
    QJsonObject project(const QString &id) const;
    // The project a saved entry belongs to: its project_id, else My workflows.
    QString projectOf(const QJsonObject &entry) const;
    QString currentProject() const { return m_currentProject; }
    void setCurrentProject(const QString &id);
    void createProject(const QJsonObject &body, Result done);
    void updateProject(const QString &id, const QJsonObject &patch, Result done);
    void deleteProject(const QString &id, Result done);
    void openProjectFolder(const QString &folder, Result done);
    void loadProject(const QString &id, Result done);
    void moveToProject(const QString &blueprintId, const QString &projectId, Result done);
    void exportProject(const QString &id, const QString &zipPath, Result done);
    void importProject(const QString &zipPath, Result done);
    void templates(Result done);
    static QString modelLabel(const QString &reference);
    static void disableItem(QComboBox *combo, int index);
    void train(const QJsonObject &graph, const QString &node, const QJsonArray &examples,
               const QJsonObject &settings, Result done);
    void jobs(const QString &blueprint, const QString &node, Result done);
    void bindTraining(const QJsonObject &graph, const QString &node, const QString &job, Result done);
    // The Adapter node wired into a model node's LoRA adapter input, or empty.
    static QJsonObject adapterSource(const QJsonObject &graph, const QJsonObject &node);
    // The ports a Workflow node takes from a child revision (an editor graph), as the backend's
    // child_ports derives them. Empty arrays when the child cannot be used that way.
    static QPair<QJsonArray, QJsonArray> childPorts(const QJsonObject &revision, const QString &operation,
                                                   const QString &itemInput);
    static QJsonObject inputContracts(const QJsonObject &graph, const QString &target);
    QStringList issues(const QJsonObject &blueprint) const;
    // Wiring that runs but probably does not do what was meant. Unlike issues(), warnings never stop a run.
    struct Warning {
        QString node;  // the id of the node to look at
        QString text;
    };
    static QList<Warning> warnings(const QJsonObject &blueprint);
    QString connectionError(const QJsonObject &blueprint, const QJsonObject &edge) const;
    bool choosesType(const QJsonObject &node, const QString &side, const QString &portId) const;
    QJsonObject withPortType(const QJsonObject &node, const QString &side, const QString &portId, const QString &type) const;
    QJsonObject connectGraph(const QJsonObject &blueprint, const QJsonObject &edge, int *droppedEdges = nullptr,
                             QString *error = nullptr) const;
    QString dropError(const QJsonObject &blueprint, const QJsonObject &edge) const;
    QJsonObject makeNode(const QString &kind, const QString &id, int x, int y) const;
    static QString id();
    static QString statusLabel(const QString &status);
    static QString duration(qint64 ms);
    static QString jsonText(const QJsonValue &value);
    static QJsonValue parseJsonValue(const QString &text);
    static QJsonObject parseRule(const QString &text);
    static QString ruleText(const QJsonObject &rule);
    static QJsonObject parseSort(const QString &text);
    static bool supportedSchema(const QJsonObject &schema);

signals:
    void savedChanged();
    void nodeLibraryChanged();
    void runChanged(const QString &id);
    void optionsChanged();
    void serviceChanged();
    void projectsChanged();

private:
    BlueprintPreview(BackendClient *backend, QObject *parent, bool persist);
    using Response = std::function<void(int, const QJsonDocument &)>;
    void request(const QString &method, const QString &path, const QJsonObject &body, Response done);
    void fetchSaved(int offset, QJsonArray entries, quint64 request);
    void submitRun(const QString &path, const QJsonObject &body, Result done);
    void refreshRuns(const QString &query, bool openChat = false);
    void rememberRun(const QJsonObject &run);
    void connectRun(const QString &id);
    void decideLive(const QString &id, const QString &choice, const QJsonObject &displayed);
    void cancelLive(const QString &id);
    void reviseLocal(const QJsonObject &revision, QJsonObject editor, Result done);
    void tick();
    bool storeBlueprints(const QJsonArray &saved);
    void seedFixtureProjects();
    void projectCall(const QString &method, const QString &path, const QJsonObject &body, Result done);
    bool storeNodeLibrary(const QJsonArray &nodes);
    void storeRuns();
    bool advance(QJsonObject &run, qint64 now) const;
    void updateRun(int index, const QJsonObject &run);

    QJsonObject m_fixtures;
    QJsonArray m_saved;
    QJsonArray m_nodeLibrary;
    QJsonArray m_runs;
    bool m_persist;
    QTimer *m_timer;
    BackendClient *m_backend;
    QByteArray m_draftsKey;
    QByteArray m_templatesKey;
    QJsonArray m_published;
    QJsonArray m_projects;
    QString m_currentProject;
    quint64 m_projectsRequest = 0;
    QString m_projectsError;
    QJsonArray m_datasets;
    QJsonArray m_documents;
    bool m_documentsKnown = false;
    QString m_serviceError;
    quint64 m_session = 0;
    quint64 m_savedRequest = 0;
    QSet<QString> m_streams;
    QHash<QString, qint64> m_cursors;
    QHash<QString, QList<Result>> m_refreshingRuns;
    QSet<QString> m_dirtyRuns;
    QSet<QString> m_staleRuns;  // The last load failed; polled until one succeeds.
    QSet<QString> m_unsettledRuns;  // Finished, with an action still shown as under way.
    QSet<QString> m_actions;
    QHash<QString, QString> m_actionErrors;
};
