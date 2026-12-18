#pragma once

#include "panels/activityentry.h"
#include "panels/basepanel.h"
#include <QJsonArray>
#include <QJsonObject>

class AdaptersPanel;
class ModelsPanel;
class Button;
class ChatStore;
class BackendClient;
class ProgressBar;
class ComboBox;
class QLabel;
class QLineEdit;
class QVBoxLayout;
class TabWidget;

class LibraryPanel : public BasePanel {
    Q_OBJECT
public:
    LibraryPanel(ModelsPanel *models, AdaptersPanel *adapters);
    void showAdapters();
    void showModels();
    QStringList chatProjects(const QString &id) const;
    void setChatStore(ChatStore *store);
    void setBackendClient(BackendClient *client);
    void recordActivity(const QString &name, const QString &action, const QString &status,
                        const QString &detail = {});
    // The newest `limit` entries of that record, newest first (Home's Recent activity).
    QList<ActivityEntry> recentActivity(int limit) const;
signals:
    void organizationChanged();
    void openChatRequested(const QString &id);
    void retryDownload(const QString &repo);
    void downloadsRequested();
    // A model downloaded from the Hub was clicked: show its Hub page.
    void openModelRequested(const QString &repo);
private:
    void updateView();
    void filterItems();
    void renderCollections();
    void renderHistory();
    void createCollection();
    void deleteCollection(bool folder, const QString &name);
    void renderCollectionContents(QVBoxLayout *layout, bool folder);
    void addChat(bool folder);
    void addFiles(bool folder);
    void organize(const QString &key, const QString &name);
    void togglePinned(const QString &key);
    static QString hubRepoOf(const QJsonObject &model);
    void save();
    void refreshStorage();

    ModelsPanel *m_models;
    AdaptersPanel *m_adapters;
    TabWidget *m_tabs;
    Button *m_action;
    Button *m_downloadsButton = nullptr;
public:
    // Live count shown on the Downloads button (empty when nothing is downloading or queued).
    void setDownloadBadge(const QString &badge);
private:
    QLabel *m_storage;
    QLabel *m_diskUsage;
    ProgressBar *m_meter;
    BackendClient *m_client = nullptr;
    QLabel *m_scopeLabel;
    QLineEdit *m_search;
    Button *m_pinned;
    Button *m_allItems = nullptr;   // clears a project/folder scope or the Pinned filter; only shown when one is set
    ComboBox *m_filter;
    ComboBox *m_sort;
    QLabel *m_results;
    QVBoxLayout *m_projects;
    QVBoxLayout *m_folders;
    QVBoxLayout *m_history;
    QJsonArray m_projectNames;
    QJsonArray m_folderNames;
    QJsonObject m_memberships;
    QJsonArray m_events;
    QJsonObject m_collectionInfo;
    ChatStore *m_chatStore = nullptr;
    QString m_openProject;
    QString m_openFolder;
    QString m_scope;
    bool m_folderScope = false;
};
