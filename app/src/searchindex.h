#pragma once
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

// One thing the title-bar search can find. kind is one of SearchIndex::kindOrder();
// meta is the short second line (model, size, status); body is text searched but not shown
// as the title (chat messages, descriptions).
struct SearchItem {
    QString kind, id, title, meta, body;
};

struct SearchHit {
    SearchItem item;
    int score = 0;
    int matchStart = -1;    // into item.title when the title matched, else -1
    int matchLength = 0;
    bool inBody = false;    // only the body matched
};

// Every kind's items in one place, ranked and grouped for the search palette.
// Scoring (case-insensitive): title prefix 100, word start in the title 80, anywhere in the
// title 60, in meta 30, in body 10. Results come grouped in kindOrder(), best first inside a
// kind, ties by title. A leading ">" searches commands only.
class SearchIndex {
public:
    void setItems(const QString &kind, const QList<SearchItem> &items);   // replaces one kind
    QList<SearchItem> items(const QString &kind) const { return m_items.value(kind); }
    QList<SearchHit> query(const QString &text, const QString &kindFilter = {}, int perKind = 5) const;
    static QStringList kindOrder();

private:
    QHash<QString, QList<SearchItem>> m_items;
};
