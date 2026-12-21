#pragma once

#include <QColor>
#include <QJsonObject>
#include <QWidget>

class BlueprintPreview;
class BusyMessage;
class Button;
class HubElideLabel;
class QGraphicsView;
class QLabel;
class QLineEdit;
class QMenu;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;
class SegmentedTabBar;

// The Blueprints start page: every project as a row (tint tile, name, folder, workflow count, last run,
// modified), a detail pane for the selected one, and the bundled templates. Opening a project, starting a new
// one and locating a missing folder are reported; the panel decides what to show next.
class BlueprintLauncher : public QWidget {
    Q_OBJECT
public:
    explicit BlueprintLauncher(BlueprintPreview *preview, QWidget *parent = nullptr);
    void refresh();
    QString selected() const;
    void select(const QString &id);
    // Points a project at the folder it lives in now (Locate…, once a folder is chosen).
    void relocate(const QString &id, const QString &folder);
    // Export… and Import…, once a file is chosen: a zip of the project's workflows and files.
    void exportTo(const QString &id, const QString &path);
    void importFrom(const QString &path);
    // The six project tints (orange, purple, blue, green, amber, slate) as theme tones.
    static QColor tintColor(const QString &tint);

signals:
    void openRequested(const QString &id);
    void newProjectRequested(const QString &templateId);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void changeEvent(QEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    QTreeWidgetItem *addRow(const QJsonObject &project);
    void showDetail();
    void locate(const QString &id);
    void refreshTemplates();
    void activate(QTreeWidgetItem *item);
    void fitColumns();
    void fitGraph();
    void countFiles(const QString &id, const QString &folder);
    void showServiceError();
    // Edit details…, Export… and Delete project…, from the detail pane's ⋯ and a row's right-click menu.
    void addProjectActions(QMenu *menu, const QString &id);
    void editProject(const QString &id);
    void chooseExport(const QString &id);
    void deleteProject(const QString &id);

    BlueprintPreview *m_preview;
    SegmentedTabBar *m_tabs;
    QStackedWidget *m_pages;
    QLineEdit *m_filter;
    QTreeWidget *m_list;
    QLabel *m_empty;
    QLabel *m_service;
    BusyMessage *m_busy;
    QWidget *m_detail;
    QGraphicsView *m_graph;
    QLabel *m_graphNote;
    HubElideLabel *m_detailName;
    HubElideLabel *m_detailFolder;
    QLabel *m_detailDescription;
    QLabel *m_missing;
    QLabel *m_workflows;
    QLabel *m_files;
    QLabel *m_runs;
    QLabel *m_model;
    QLabel *m_lastRun;
    Button *m_open;
    Button *m_reveal;
    Button *m_locate;
    Button *m_more;
    QVBoxLayout *m_templates;
    QString m_selected;
    QString m_detailShown;   // the project the detail pane has loaded, so a refresh does not blank it
    quint64 m_detailRequest = 0;
};
