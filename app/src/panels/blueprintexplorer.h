#pragma once

#include <QHash>
#include <QJsonArray>
#include <QWidget>

class BlueprintPreview;
class QFileSystemModel;
class QLabel;
class QListWidget;
class QTimer;
class QTreeView;
class QVBoxLayout;

// The open project's left column: its workflows (New workflow), the files in its folder (read-only) and its
// recent runs. It only reports what was chosen; BlueprintPanel opens it.
class BlueprintExplorer : public QWidget {
    Q_OBJECT
public:
    explicit BlueprintExplorer(BlueprintPreview *preview, QWidget *parent = nullptr);
    // Shows projectId's workflows, files and runs, with current marked as the open workflow.
    void setProject(const QString &projectId, const QString &current = {});
    QString project() const { return m_project; }
    // The workflows listed, as saved summaries.
    QJsonArray workflows() const { return m_workflows; }
    void refresh();
    void refreshRuns();

signals:
    void workflowActivated(const QString &id);
    void runActivated(const QString &id);
    void newWorkflowRequested();
    void workflowMenuRequested(const QString &id, const QPoint &globalPosition);

private:
    void showFolder(const QString &folder);
    void showRuns(const QJsonArray &runs);

    BlueprintPreview *m_preview;
    QString m_project;
    QString m_current;
    QJsonArray m_workflows;
    QListWidget *m_workflowList;
    QTreeView *m_files;
    QFileSystemModel *m_fileModel = nullptr;
    QString m_shownFolder;   // empty while the folder is missing
    QLabel *m_filesNote;
    QWidget *m_reveal;
    QListWidget *m_runList;
    QLabel *m_runsNote;
    quint64 m_runsRequest = 0;
    QTimer *m_runsRefresh;
    QHash<QString, QString> m_runStatuses;
};
