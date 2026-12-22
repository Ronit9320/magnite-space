#pragma once
#include "searchindex.h"

#include <QJsonArray>

// Turns the backend's existing lists into search items (one function per kind).
// Each takes the route's JSON array as-is; malformed entries are skipped.
namespace SearchItems {
QList<SearchItem> models(const QJsonArray &records);       // GET /models
QList<SearchItem> adapters(const QJsonArray &records);     // GET /adapters
QList<SearchItem> datasets(const QJsonArray &records);     // GET /datasets
QList<SearchItem> knowledge(const QJsonArray &records);    // GET /rag/documents
QList<SearchItem> runs(const QJsonArray &jobs);            // GET /training/jobs
// GET /blueprints and GET /blueprints/projects: the projects, then their workflows. A project's id is
// "project:<id>", a workflow's is its own.
QList<SearchItem> blueprints(const QJsonArray &revisions, const QJsonArray &projects = {});
// The commands the palette offers (ids are routed by MainWindow::openSearchItem).
QList<SearchItem> commands();
// "Activate adapter support-tone-v1": one command per saved adapter (id "activate-adapter:<adapter id>").
QList<SearchItem> adapterCommands(const QJsonArray &records);
QString adapterCommandId(const QString &adapterId);
// The text around the first `needle` in `body`, quoted: “…keep the tone calm…”.
QString snippet(const QString &body, const QString &needle, int width = 48);
}  // namespace SearchItems
