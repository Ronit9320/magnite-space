#pragma once

#include <QDateTime>
#include <QString>

// One entry of the library activity record ("example/model", "Download", "Failed", "Connection interrupted").
struct ActivityEntry {
    QString name, action, status, detail;
    QDateTime time;
    bool operator==(const ActivityEntry &) const = default;
};
