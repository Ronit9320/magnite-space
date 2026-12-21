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

// A size in the few characters a meter has room for: "7.3G", "12G", "512M".
inline QString compactSize(double bytes) {
    if (bytes < 1e9) return QString::number(qRound(qMax(0.0, bytes) / 1e6)) + QStringLiteral("M");
    const double gb = bytes / 1e9;
    return QString::number(gb, 'f', gb < 10 ? 1 : 0) + QStringLiteral("G");
}

// Memory in use as a short pair for the status bar: "7.3/12 GB" (or "512 MB/6.4 GB" below 0.1 GB).
inline QString memoryShort(double usedBytes, double totalBytes) {
    const auto gb = [](double bytes) {
        const double value = bytes / 1e9;
        return value >= 10 || qFuzzyCompare(value, qRound(value) + 0.0) ? QString::number(qRound(value)) : QString::number(value, 'f', 1);
    };
    const QString used = usedBytes < 1e8 ? QString::number(qRound(qMax(0.0, usedBytes) / 1e6)) + QStringLiteral(" MB") : gb(usedBytes);
    return used + QStringLiteral("/") + gb(totalBytes) + QStringLiteral(" GB");
}

// A GPU's model without the vendor's marketing words: "NVIDIA GeForce RTX 3060 Laptop GPU" -> "RTX 3060".
inline QString shortDeviceName(QString name) {
    for (const char *word : {"NVIDIA ", "GeForce ", "AMD ", "Intel(R) ", "(R)", "(TM)", " Laptop GPU", " GPU"})
        name.remove(QString::fromLatin1(word), Qt::CaseInsensitive);
    return name.simplified();
}
