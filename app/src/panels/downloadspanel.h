#pragma once

#include "panels/basepanel.h"

#include <QHash>
#include <QPointer>

class DownloadManager;
class ProgressBar;
class QLabel;
class QPushButton;
class QVBoxLayout;

// Downloads workspace: what is downloading now, the queue, unfinished downloads
// left in the model cache, and finished/failed/cancelled history with retry.
class DownloadsPanel : public BasePanel {
    Q_OBJECT
public:
    explicit DownloadsPanel(DownloadManager *downloads, QWidget *parent = nullptr);
    void useAsTab();

signals:
    void openRepository(const QString &repo);
    void signInRequested();                        // a failure needs a Hugging Face sign-in
    void browseRequested();
    void closeRequested();

protected:
    void showEvent(QShowEvent *event) override;

private:
    void rebuild();
    QWidget *m_title = nullptr;
    QWidget *m_close = nullptr;
    void updateLive();
    void renderPending();
    void renderPartials();
    void renderHistory();
    QString structure() const;

    struct LiveRow {
        QPointer<QLabel> status;
        QPointer<QLabel> pill;
        QPointer<ProgressBar> bar;
        QPointer<QPushButton> cancel;
    };

    DownloadManager *m_downloads;
    QVBoxLayout *m_pending = nullptr;
    QVBoxLayout *m_partials = nullptr;
    QVBoxLayout *m_history = nullptr;
    QWidget *m_partialCard = nullptr;
    QPushButton *m_clearHistory = nullptr;
    QLabel *m_summary = nullptr;
    QHash<QString, LiveRow> m_live;
    QString m_structure;
};
