#include "attachments.h"

#include <QRegularExpression>

namespace Attachments {

namespace {
QString escapeAttr(QString value) {
    return value.replace('&', "&amp;").replace('"', "&quot;").replace('<', "&lt;");
}
QString unescapeAttr(QString value) {
    return value.replace("&lt;", "<").replace("&quot;", "\"").replace("&amp;", "&");
}
}  // namespace

QJsonObject toJson(const Attachment &item) {
    QJsonObject out{{"name", item.name}, {"path", item.path}, {"kind", item.kind}, {"bytes", double(item.bytes)},
                    {"chars", item.chars}, {"tokens", item.tokens}, {"text", item.text}};
    if (!item.input.isEmpty()) out["input"] = item.input;
    return out;
}

std::optional<Attachment> fromJson(const QJsonValue &value) {
    if (!value.isObject()) return std::nullopt;
    const QJsonObject o = value.toObject();
    if (!o.value("name").isString() || !o.value("text").isString()) return std::nullopt;
    for (const char *key : {"path", "kind", "input"})
        if (o.contains(key) && !o.value(key).isString()) return std::nullopt;
    for (const char *key : {"bytes", "chars", "tokens"})
        if (o.contains(key) && !o.value(key).isDouble()) return std::nullopt;
    Attachment item;
    item.name = o.value("name").toString();
    item.path = o.value("path").toString();
    item.kind = o.value("kind").toString();
    item.bytes = qint64(o.value("bytes").toDouble());
    item.chars = o.value("chars").toInt();
    item.tokens = o.value("tokens").toInt();
    item.text = o.value("text").toString();
    item.input = o.value("input").toString();
    return item;
}

Attachment fromExtract(const QJsonObject &reply) {
    return fromJson(reply).value_or(Attachment{});
}

QJsonArray toJsonArray(const QList<Attachment> &items) {
    QJsonArray out;
    for (const auto &item : items) out.append(toJson(item));
    return out;
}

QList<Attachment> fromJsonArray(const QJsonArray &items) {
    QList<Attachment> out;
    for (const auto &value : items)
        if (auto item = fromJson(value)) out.append(*item);
    return out;
}

QString envelope(const Attachment &item) {
    return QStringLiteral("<attached_file name=\"%1\" path=\"%2\">\n%3\n</attached_file>")
        .arg(escapeAttr(item.name), escapeAttr(item.path), item.text);
}

QString compose(const QList<Attachment> &items, const QString &text) {
    QString out;
    for (const auto &item : items) out += envelope(item) + QStringLiteral("\n\n");
    return out + text;
}

QString compose(const QJsonArray &items, const QString &text) {
    return items.isEmpty() ? text : compose(fromJsonArray(items), text);
}

QString split(const QString &content, QList<Attachment> *found) {
    static const QRegularExpression open(QStringLiteral(R"re(\A<attached_file name="([^"]*)" path="([^"]*)">\n)re"));
    static const QString close = QStringLiteral("\n</attached_file>\n\n");
    QString rest = content;
    while (true) {
        const auto match = open.match(rest);
        if (!match.hasMatch()) break;
        const int start = int(match.capturedLength());
        // The first close tag ends the file (compose() always follows it with a blank line, even before an
        // empty text). File text that itself contains that tag is cut there, which only affects what the
        // transcript shows, never what the model was sent.
        const int end = int(rest.indexOf(close, start));
        if (end < 0) break;
        if (found) {
            Attachment item;
            item.name = unescapeAttr(match.captured(1));
            item.path = unescapeAttr(match.captured(2));
            item.text = rest.mid(start, end - start);
            item.chars = int(item.text.size());
            found->append(item);
        }
        rest = rest.mid(end + close.size());
    }
    return rest;
}

QString sizeLabel(qint64 bytes) {
    if (bytes < 1024) return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024) return QStringLiteral("%1 KB").arg((bytes + 512) / 1024);
    return QStringLiteral("%1 MB").arg(double(bytes) / (1024 * 1024), 0, 'f', bytes < 10 * 1024 * 1024 ? 1 : 0);
}

}  // namespace Attachments
