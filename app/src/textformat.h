#pragma once

#include <QLocale>
#include <QString>

// "1 adapter", "2 adapters", "1,204 chunks": counts in UI text never read "adapter(s)".
inline QString countOf(qint64 n, const QString &singular, const QString &plural = QString()) {
    const QString noun = n == 1 ? singular : (plural.isEmpty() ? singular + QLatin1Char('s') : plural);
    return QLocale().toString(n) + QLatin1Char(' ') + noun;
}

// Byte sizes everywhere in the app: decimal (SI) units like the Hugging Face Hub, one decimal.
inline QString formatBytes(qint64 bytes) {
    return QLocale().formattedDataSize(bytes < 0 ? 0 : bytes, 1, QLocale::DataSizeSIFormat);
}

#include <QDateTime>

// One way to show a backend timestamp: "19 Nov 2026" or "19 Nov 2026, 12:24" in
// local time. Text that is not a timestamp is returned unchanged.
inline QString displayDate(const QDateTime &time, bool withTime = false) {
    if (!time.isValid()) return {};
    return time.toLocalTime().toString(withTime ? QStringLiteral("d MMM yyyy, HH:mm") : QStringLiteral("d MMM yyyy"));
}
inline QString displayDate(const QString &iso, bool withTime = false) {
    QDateTime time = QDateTime::fromString(iso, Qt::ISODateWithMs);
    if (!time.isValid()) time = QDateTime::fromString(iso, Qt::ISODate);
    if (!time.isValid()) return iso;
    return displayDate(time, withTime);
}
// The clock part of a timestamp, as displayDate shows it ("Today 09:12").
inline QString displayClock(const QDateTime &time) {
    return time.isValid() ? time.toLocalTime().toString(QStringLiteral("HH:mm")) : QString();
}

// Memory in use against the total, each side in its own unit: "11.5 MB of 6.4 GB", "7.3 GB of 12.0 GB".
// The status bar, sidebar, Home and Training all read memory through this, so they never disagree.
inline QString memoryUse(double usedBytes, double totalBytes) {
    return formatBytes(static_cast<qint64>(usedBytes)) + QStringLiteral(" of ") + formatBytes(static_cast<qint64>(totalBytes));
}
