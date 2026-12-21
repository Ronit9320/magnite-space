#pragma once

#include "textformat.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <QString>
#include <QtGlobal>
#include <cmath>
#include <optional>

// One definition of the numbers a training run shows, shared by every view of it.
namespace TrainingFormat {

// The last logged training-step loss. The backend's job "loss" field is replaced by
// the trainer's run average when a run completes, so it is not used for the headline.
inline std::optional<double> latestLoss(const QJsonArray &history) {
    std::optional<double> loss;
    for (const auto &value : history) {
        const QJsonValue entry = value.toObject().value(QStringLiteral("loss"));
        if (entry.isDouble() && std::isfinite(entry.toDouble())) loss = entry.toDouble();
    }
    return loss;
}

inline QString lossLabel(const QString &status) {
    return status == QLatin1String("running") || status == QLatin1String("queued") ? QStringLiteral("Training loss")
                                                                                   : QStringLiteral("Final loss");
}

// Completed steps out of planned steps; a finished run is 100%. Only a run with no
// step plan yet falls back to the backend's progress field.
inline int progressPercent(int step, int total, double backendProgress, const QString &status) {
    if (status == QLatin1String("done")) return 100;
    if (total > 0) return qBound(0, int(std::floor(100.0 * qMax(0, step) / total)), 100);
    return std::isfinite(backendProgress) ? qBound(0, qRound(backendProgress), 100) : 0;
}

// "Epoch 0.4 of 3"; before any epoch is measured, "3 epochs planned".
inline QString epochText(double epoch, int epochs) {
    if (!std::isfinite(epoch) || epoch < 0) return countOf(epochs, QStringLiteral("epoch")) + QStringLiteral(" planned");
    return QStringLiteral("Epoch %1 of %2").arg(epoch, 0, 'f', 1).arg(epochs);
}

// "test2 · 4 Dec 15:30 · #a1b2c3": the date and a short id tell same-named runs apart.
inline QString runLabel(const QJsonObject &job) {
    QString name = job.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty()) name = QStringLiteral("Untitled run");
    QStringList parts{name};
    const auto created = QDateTime::fromString(job.value(QStringLiteral("created_at")).toString(), Qt::ISODate);
    if (created.isValid()) parts << created.toLocalTime().toString(QStringLiteral("d MMM HH:mm"));
    parts << QStringLiteral("#") + job.value(QStringLiteral("id")).toString().left(6);
    return parts.join(QStringLiteral(" · "));
}

// A name no listed run has: "test2" -> "test2 2" -> "test2 3"; "my run 2" counts on to "my run 3".
// An empty name stays empty: the backend names those runs itself.
inline QString uniqueRunName(const QString &name, const QStringList &existing) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || !existing.contains(trimmed)) return trimmed;
    static const QRegularExpression numbered(QStringLiteral("^(.*\\S) (\\d+)$"));
    QString base = trimmed;
    int next = 2;
    if (const auto match = numbered.match(trimmed); match.hasMatch()) {
        base = match.captured(1);
        next = match.captured(2).toInt() + 1;
    }
    while (existing.contains(base + QLatin1Char(' ') + QString::number(next))) ++next;
    return base + QLatin1Char(' ') + QString::number(next);
}

// "~7.8 GB" when both ends read the same, otherwise "~7.0 GB–7.8 GB".
inline QString memoryRange(double low, double high) {
    const QString a = formatBytes(static_cast<qint64>(low)), b = formatBytes(static_cast<qint64>(high));
    return QStringLiteral("~") + (a == b ? b : a + QStringLiteral("–") + b);
}

// What to change when a run may not fit, naming only settings that can still go down:
// batch above 1, sequence above 128 tokens, rank above 4, 4-bit where available and off.
inline QString memoryAdvice(int batch, int maxLength, int rank, bool quantizationAvailable, bool quantized) {
    QStringList options;
    if (batch > 1) options << QStringLiteral("a smaller batch size");
    if (maxLength > 128) options << QStringLiteral("a shorter max sequence length");
    if (rank > 4) options << QStringLiteral("a lower LoRA rank");
    if (quantizationAvailable && !quantized) options << QStringLiteral("4-bit precision (QLoRA)");
    options << QStringLiteral("a smaller base model");
    QString list = options.takeLast();
    if (!options.isEmpty()) list = options.join(QStringLiteral(", ")) + QStringLiteral(" or ") + list;
    return QStringLiteral("May exceed available memory. Try ") + list + QLatin1Char('.');
}

// A dataset preview from GET /datasets/{id}/preview: what kind of samples it holds, how many,
// and the first two as "“prompt” → “reply”" (chat) or "“text”" (plain text).
inline QString datasetPreviewText(const QJsonObject &preview) {
    const QString kind = preview.value(QStringLiteral("kind")).toString();
    QStringList lines{(kind == QLatin1String("chat") ? QStringLiteral("Chat conversations")
                       : kind == QLatin1String("mixed") ? QStringLiteral("Chat and plain text")
                                                        : QStringLiteral("Plain text"))
                      + QStringLiteral(" · ") + countOf(preview.value(QStringLiteral("total")).toInt(), QStringLiteral("row"))};
    auto quote = [](QString text) {
        text = text.simplified();
        if (text.size() > 80) text = text.left(79).trimmed() + QStringLiteral("…");
        return QStringLiteral("“") + text + QStringLiteral("”");
    };
    const auto rows = preview.value(QStringLiteral("rows")).toArray();
    for (int i = 0; i < rows.size() && i < 2; ++i) {
        const auto row = rows.at(i).toObject();
        if (!row.contains(QStringLiteral("messages"))) { lines << quote(row.value(QStringLiteral("text")).toString()); continue; }
        QString prompt, reply;
        for (const auto &value : row.value(QStringLiteral("messages")).toArray()) {
            const auto message = value.toObject();
            const QString role = message.value(QStringLiteral("role")).toString();
            if (role == QLatin1String("user") && prompt.isEmpty()) prompt = message.value(QStringLiteral("content")).toString();
            if (role == QLatin1String("assistant")) reply = message.value(QStringLiteral("content")).toString();
        }
        lines << quote(prompt) + QStringLiteral(" → ") + quote(reply);
    }
    return lines.join(QLatin1Char('\n'));
}

}  // namespace TrainingFormat
