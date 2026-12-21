#pragma once

#include "widgets/settingswindow.h"

#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <functional>

class QLabel;
class QPushButton;
class ToggleSwitch;

// What Discover's model list is narrowed by. The task is asked of the Hub (it pages the results);
// the rest narrow the loaded results here.
struct HubFilters {
    QString task;               // a Hub pipeline tag; empty for every task
    QSet<QString> formats;      // "gguf", "safetensors"
    QSet<QString> sizes;        // keys of sizeBands()
    bool commercial = false;    // licenses that allow commercial use
    bool noSignUp = false;      // repositories that need no access request
    bool fits = false;          // fits or is tight in the memory free now

    static QStringList taskTags();                       // the Task chips, in order
    static QString taskName(const QString &tag);         // "Text generation"
    static QList<QPair<QString, QString>> sizeBands();   // key, label
    static bool commercialLicense(const QString &license);
    // A Hub search result against the filters this side of the Hub (task excluded). available is
    // the memory free now in bytes; 0 when unknown, and then "fits" keeps nothing.
    bool keeps(const QJsonObject &model, double available) const;
    // Filters that differ from Discover's opening state (defaultTask, nothing else set).
    int activeCount(const QString &defaultTask) const;
    // "Text generation · GGUF · 1B to 4B · fits this computer"; empty when nothing narrows the list.
    QString summary() const;
    bool operator==(const HubFilters &other) const = default;
};

// Discover's Filters dialog: Task, Format, Size and License chips and "Only models that fit this
// computer". Its main button says how many loaded models the choices keep.
class HubFilterDialog : public SettingsDetailDialog {
    Q_OBJECT
public:
    using Counter = std::function<int(const HubFilters &)>;
    // counter counts the loaded models the filters keep; hardware describes this computer.
    HubFilterDialog(const HubFilters &filters, const QString &defaultTask, const QString &hardware,
                    Counter counter, QWidget *parent = nullptr);
    HubFilters filters() const { return m_filters; }

signals:
    void deviceDetailsRequested();   // the hardware line under "Only models that fit this computer"

private:
    void sync();   // chips and switch from m_filters, then the Show button's count

    HubFilters m_filters;
    HubFilters m_opened;          // the filters the dialog opened with
    QString m_defaultTask;
    Counter m_counter;
    QList<QPushButton *> m_chips;
    ToggleSwitch *m_fits = nullptr;
    QPushButton *m_show = nullptr;
};
