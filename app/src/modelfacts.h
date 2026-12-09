#pragma once

#include "textformat.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QRegularExpression>
#include <QString>

// Facts about a Hub model that more than one view shows, decided in one place.
namespace ModelFacts {

// The full quantisation name in a GGUF file name, upper-case: "IQ4_NL", "UD-Q4_K_XL",
// "Q8_0", "BF16". Empty when the name carries none.
inline QString quantLabel(const QString &path) {
    static const QRegularExpression pattern(
        QStringLiteral("(?:^|[-_.])((?:UD-)?(?:I?Q\\d(?:_[A-Z0-9]+)*|BF16|F16|F32))(?=[-_.]|$)"),
        QRegularExpression::CaseInsensitiveOption);
    QString name = path.section('/', -1);
    if (name.endsWith(QStringLiteral(".gguf"), Qt::CaseInsensitive)) name.chop(5);
    QString found;
    auto matches = pattern.globalMatch(name);
    while (matches.hasNext()) found = matches.next().captured(1);   // the last one: "Q3-...-Q4_K_M"
    return found.toUpper();
}

// Single-file GGUF variants: no projector files, and no shards (one shard is not the variant's size).
inline bool isVariantFile(const QString &path) {
    static const QRegularExpression shard(QStringLiteral("-\\d{5}-of-\\d{5}"));
    return path.endsWith(QStringLiteral(".gguf"), Qt::CaseInsensitive) && !path.contains(QStringLiteral("mmproj"), Qt::CaseInsensitive)
           && !shard.match(path).hasMatch();
}

// The variant a memory estimate starts from: Q4_K_M (a common quality/size balance) when offered,
// otherwise the smallest. Variants are (path, size in bytes; negative when unknown). -1 when empty.
inline int preferredVariant(const QList<QPair<QString, double>> &variants) {
    int smallest = -1;
    for (int i = 0; i < variants.size(); ++i) {
        const auto quant = quantLabel(variants[i].first);
        if (quant == QStringLiteral("Q4_K_M") || quant == QStringLiteral("UD-Q4_K_M")) return i;
        const double size = variants[i].second;
        if (smallest < 0 || (size > 0 && (variants[smallest].second <= 0 || size < variants[smallest].second))) smallest = i;
    }
    return smallest;
}

inline bool ggufOnly(const QJsonObject &model) {
    const auto formats = model.value("formats").toArray();
    return formats.contains(QStringLiteral("gguf")) && !formats.contains(QStringLiteral("safetensors"))
           && !formats.contains(QStringLiteral("pytorch"));
}

struct WeightFact {
    QString label;
    QString value;     // empty when unknown
    QString tooltip;
};

// GGUF-only repositories ship quantised files, so a two-bytes-per-parameter figure
// would be wrong: they show their smallest model file once the file list is known.
inline WeightFact weightFact(const QJsonObject &model) {
    if (ggufOnly(model)) {
        double smallest = -1;
        for (const auto &value : model.value("files").toArray()) {
            const auto file = value.toObject();
            const double size = file.value("size_bytes").toDouble(-1);
            if (isVariantFile(file.value("path").toString()) && size > 0 && (smallest < 0 || size < smallest)) smallest = size;
        }
        return {QStringLiteral("Smallest GGUF"), smallest > 0 ? formatBytes(static_cast<qint64>(smallest)) : QString(),
                QStringLiteral("Size of the smallest GGUF variant. Open the model to compare variants.")};
    }
    const double parameters = model.value("parameters").toDouble();
    return {QStringLiteral("FP16 weights"), parameters > 0 ? formatBytes(static_cast<qint64>(parameters * 2)) : QString(),
            QStringLiteral("FP16 weight size assumes two bytes per parameter. Cache and runtime overhead need additional memory.")};
}

enum class Fit { Unknown, Fits, Tight, TooLarge };
// Weights + KV cache against memory free right now: up to 75% fits, up to 100% is tight
// (other apps and runtime overhead may push it over), beyond that it does not fit.
inline Fit memoryFit(double needed, double available) {
    if (!(needed > 0) || !(available > 0)) return Fit::Unknown;
    if (needed <= 0.75 * available) return Fit::Fits;
    return needed <= available ? Fit::Tight : Fit::TooLarge;
}

// A search card knows only the parameter count, not the cache shape, so it estimates:
// FP16 weights (two bytes a parameter), or about 4.8 bits a parameter for a GGUF-only
// repository (its usual Q4_K_M variant), plus a fifth for the KV cache and runtime.
// 0 when the parameter count is unknown. The model page gives the exact figure.
inline double cardMemoryNeeded(const QJsonObject &model, bool fourBit = false) {
    const double parameters = model.value("parameters").toDouble();
    if (!(parameters > 0)) return 0;
    return parameters * (fourBit || ggufOnly(model) ? 0.6 : 2.0) * 1.2;
}

// The short verdict a card shows; empty when nothing can be said.
inline QString fitBadge(Fit fit) {
    switch (fit) {
        case Fit::Fits: return QStringLiteral("Runs well");
        case Fit::Tight: return QStringLiteral("Tight");
        case Fit::TooLarge: return QStringLiteral("Too large");
        case Fit::Unknown: break;
    }
    return {};
}

// The line under a card's figures: what the model needs and what that means here.
inline QString fitNote(const QJsonObject &model, double available) {
    const double needed = cardMemoryNeeded(model);
    const Fit fit = memoryFit(needed, available);
    if (fit == Fit::Unknown) return {};
    QString note = QStringLiteral("Needs about ") + formatBytes(static_cast<qint64>(needed));
    if (ggufOnly(model)) note += QStringLiteral(" at 4-bit");
    if (fit == Fit::Tight) return note + QStringLiteral(" · close other apps first");
    if (fit == Fit::TooLarge && !ggufOnly(model) && memoryFit(cardMemoryNeeded(model, true), available) != Fit::TooLarge)
        return note + QStringLiteral(" · a 4-bit GGUF would fit");
    return note + QStringLiteral(" · ") + formatBytes(static_cast<qint64>(available)) + QStringLiteral(" free");
}

inline QString fitText(Fit fit, bool gpu) {
    const QString memory = gpu ? QStringLiteral("available GPU memory") : QStringLiteral("available memory");
    switch (fit) {
        case Fit::Fits: return QStringLiteral("Fits in ") + memory;
        case Fit::Tight: return QStringLiteral("Tight fit · close other apps first");
        case Fit::TooLarge: return QStringLiteral("Too large for ") + memory;
        case Fit::Unknown: break;
    }
    return QStringLiteral("MEMORY ESTIMATE");
}

}  // namespace ModelFacts
