#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

#include <optional>

// A file attached to a conversation message. Chat and Tool mode carry its extracted text; Blueprint
// mode carries only a path (kind "file" or "folder", text empty). Pure data, no widgets.
struct Attachment {
    QString name;
    QString path;
    QString kind;      // pdf | html | md | text   (Blueprint: file | folder)
    qint64 bytes = 0;
    int chars = 0;
    int tokens = 0;
    QString text;
    QString input;     // Blueprint: the Input node this path fills; empty otherwise
};

namespace Attachments {

constexpr int kMaxPerMessage = 10;

QJsonObject toJson(const Attachment &item);
// nullopt when a field has the wrong type or name/text is missing (a saved chat is then rejected whole).
std::optional<Attachment> fromJson(const QJsonValue &value);
// The backend's /attachments/extract reply as an attachment.
Attachment fromExtract(const QJsonObject &reply);
QJsonArray toJsonArray(const QList<Attachment> &items);
QList<Attachment> fromJsonArray(const QJsonArray &items);   // malformed entries are skipped

// How one file is shown to the model; identical to backend.attachments.envelope().
QString envelope(const Attachment &item);
// The files' envelopes in order, each followed by a blank line, then the typed text.
QString compose(const QList<Attachment> &items, const QString &text);
QString compose(const QJsonArray &items, const QString &text);
// Takes leading envelopes off `content` (as compose() writes them) and returns the text after them.
// Attachments found go to `found` (name, path, text; kind left empty).
QString split(const QString &content, QList<Attachment> *found);

// "notes.md · 12 KB" style size text.
QString sizeLabel(qint64 bytes);

}  // namespace Attachments
