#pragma once

#include "widgets/settingswindow.h"

#include <QHash>
#include <QJsonObject>

class ProgressBar;
class QLabel;
class QVBoxLayout;

// This computer at a glance, opened from the sidebar's hardware card: live graphics card, processor and memory
// readings, free disk space, and the versions of what runs the models. Readings that are not available are left out.
class SystemDialog : public SettingsDetailDialog {
    Q_OBJECT
public:
    explicit SystemDialog(QWidget *parent = nullptr);
    // A /training/telemetry reading; the main window already polls it.
    void setTelemetry(const QJsonObject &telemetry);
    // The /system/capabilities report.
    void setCapabilities(const QJsonObject &report);
    // The value shown in a row ("gpu", "vram", "thermal", "cpu", "ram", "disk", "torch", …); empty when it is hidden.
    QString value(const QString &key) const;

signals:
    void graphicsSettingsRequested();

protected:
    void showEvent(QShowEvent *event) override;

private:
    struct Row {
        QWidget *frame = nullptr;
        QLabel *caption = nullptr;
        QLabel *value = nullptr;
        ProgressBar *bar = nullptr;
    };
    QLabel *section(const QString &title);   // a heading and the name under it
    void addRow(const QString &key, const QString &caption, bool bar = false);
    // An empty text hides the row; percent below 0 hides its bar.
    void setRow(const QString &key, const QString &text, double percent = -1);
    void render();
    void fit();

    QScrollArea *m_scroll = nullptr;
    QVBoxLayout *m_body = nullptr;
    QLabel *m_gpuName = nullptr;
    QLabel *m_cpuName = nullptr;
    QHash<QString, Row> m_rows;
    QJsonObject m_telemetry, m_report;
    QString m_shown;   // which rows show: the window is fitted again only when that changes
};
