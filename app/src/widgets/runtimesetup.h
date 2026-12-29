#pragma once

#include <QFrame>
#include <QJsonObject>

class Button;
class GraphicsCardView;
class QLabel;
class PackageList;
class QPlainTextEdit;
class QSettings;
class QTimer;

// One view for the loading page and Settings → Runtime. Diagnostics owns the install job.
class RuntimeSetup : public QFrame {
    Q_OBJECT
public:
    explicit RuntimeSetup(bool firstLaunch, QWidget* parent = nullptr);
    static bool shouldOffer(const QSettings& preferences);
    static void remember(QSettings& preferences, const QString& choice);
    void probing();
    void restarting();   // the local service is on its way back
    void setFeature(const QString& id) { m_feature = id; }
    void setReport(const QJsonObject& report);
    void setJob(const QJsonObject& job);
    void setMessage(const QString& text);
    void continueIfIdle();
    void focusContinue();

signals:
    void finished(const QString& choice, bool openSettings);
    void installRequested(const QJsonObject& row);
    void cancelRequested();
    void restartRequested();

private:
    void finish(bool openSettings);
    void updateRestart();
    bool m_firstLaunch, m_engaged = false, m_finished = false, m_jobStaged = false, m_rowStaged = false;
    QString m_choice, m_feature;
    QLabel *m_machine, *m_torch, *m_notice, *m_explanation;
    GraphicsCardView* m_graphics;
    PackageList* m_packages;
    Button *m_continue, *m_details, *m_restart;
    QPlainTextEdit* m_log;
    QTimer* m_deadline;
};
