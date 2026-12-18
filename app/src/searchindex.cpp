#include "searchindex.h"

#include <algorithm>

namespace {

// Where `needle` first starts a word in `title` (start of text, or after a non-letter/digit).
int wordStart(const QString &title, const QString &needle) {
    for (int at = title.indexOf(needle, 0, Qt::CaseInsensitive); at >= 0;
         at = title.indexOf(needle, at + 1, Qt::CaseInsensitive)) {
        if (at == 0 || !title.at(at - 1).isLetterOrNumber()) return at;
    }
    return -1;
}

// Score one item; 0 when the text is nowhere in it.
SearchHit score(const SearchItem &item, const QString &needle) {
    SearchHit hit{item, 0, -1, 0, false};
    if (needle.isEmpty()) { hit.score = 1; return hit; }   // a lone ">" lists every command
    if (item.title.startsWith(needle, Qt::CaseInsensitive)) {
        hit.score = 100; hit.matchStart = 0;
    } else if (const int at = wordStart(item.title, needle); at >= 0) {
        hit.score = 80; hit.matchStart = at;
    } else if (const int any = item.title.indexOf(needle, 0, Qt::CaseInsensitive); any >= 0) {
        hit.score = 60; hit.matchStart = any;
    } else if (item.meta.contains(needle, Qt::CaseInsensitive)) {
        hit.score = 30;
    } else if (item.body.contains(needle, Qt::CaseInsensitive)) {
        hit.score = 10; hit.inBody = true;
    }
    if (hit.matchStart >= 0) hit.matchLength = needle.size();
    return hit;
}

}  // namespace

void SearchIndex::setItems(const QString &kind, const QList<SearchItem> &items) { m_items[kind] = items; }

QList<SearchHit> SearchIndex::query(const QString &text, const QString &kindFilter, int perKind) const {
    QString needle = text.trimmed();
    QString only = kindFilter;
    if (needle.startsWith('>')) { only = "command"; needle = needle.mid(1).trimmed(); }
    else if (needle.isEmpty()) return {};

    QList<SearchHit> results;
    for (const QString &kind : kindOrder()) {
        if (!only.isEmpty() && kind != only) continue;
        QList<SearchHit> hits;
        for (const SearchItem &item : m_items.value(kind)) {
            SearchHit hit = score(item, needle);
            if (hit.score > 0) hits.append(hit);
        }
        std::stable_sort(hits.begin(), hits.end(), [](const SearchHit &a, const SearchHit &b) {
            if (a.score != b.score) return a.score > b.score;
            return a.item.title.compare(b.item.title, Qt::CaseInsensitive) < 0;
        });
        if (perKind > 0 && hits.size() > perKind) hits = hits.mid(0, perKind);
        results += hits;
    }
    return results;
}

QStringList SearchIndex::kindOrder() {
    return {"command", "chat", "model", "adapter", "dataset", "run", "blueprint", "knowledge", "setting", "help"};
}
