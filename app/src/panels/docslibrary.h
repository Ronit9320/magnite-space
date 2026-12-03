#pragma once
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QStringList>
#include <QUrl>

struct DocsSection {
    QString id, title, html, text;
};
struct DocsArticle {
    QString id, title, shortTitle, group, type, icon, description;
    QStringList sources, related;
    QList<DocsSection> sections;
};
struct DocsSource {
    QString id, label, location;
    bool local = false;
};
struct DocsExample {
    QString id, name, filename, content;
};
struct DocsMatch {
    QString articleId, sectionId, heading, snippet;
    int score = 0;
};

// Read-only, embedded editorial content. No network or backend dependency.
class DocsLibrary {
  public:
    bool load(const QString &resource = QStringLiteral(":/docs/catalog.json"));
    QString error() const { return m_error; }
    const QList<DocsArticle> &articles() const { return m_articles; }
    const DocsArticle *article(const QString &id) const;
    const DocsSource *source(const QString &id) const;
    const DocsExample *example(const QString &id) const;
    // Subjects in reading order: the catalog's "groups" list, then any other group in article order.
    QStringList groups() const;
    QString groupDescription(const QString &group) const { return m_groupDescriptions.value(group); }
    // The article before/after `id` in reading order, or nullptr at either end.
    const DocsArticle *neighbor(const QString &id, int direction) const;
    QStringList types() const;
    QList<DocsMatch> search(const QString &query) const;
    // Articles whose text links to `id`: one entry per linking article, naming the first section with the link.
    QList<DocsMatch> backlinks(const QString &id) const;
    // Estimated reading time in whole minutes (about 220 words a minute).
    int readingMinutes(const QString &id) const;
    QStringList sourceIds() const { return m_sources.keys(); }
    static QString plainText(const QString &html);
    static QStringList terms(const QString &query);
    static QString highlight(const QString &text, const QStringList &words);
    static QUrl articleLink(const QString &id, const QString &section = {});
    static bool parseArticleLink(const QUrl &link, QString *id, QString *section);

  private:
    QList<DocsArticle> m_articles;
    QMap<QString, DocsSource> m_sources;
    QMap<QString, DocsExample> m_examples;
    QStringList m_groupOrder;
    QMap<QString, QString> m_groupDescriptions;
    QString m_error;
};
