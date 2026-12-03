#include "panels/docslibrary.h"
#include "build_features.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QTextDocument>
#include <QUrlQuery>
#include <algorithm>

namespace {
QStringList strings(const QJsonValue &value) {
    QStringList result;
    for (const auto &item : value.toArray())
        if (item.isString())
            result << item.toString();
    return result;
}
bool validId(const QString &id) { return QRegularExpression("^[a-z0-9]+(?:-[a-z0-9]+)*$").match(id).hasMatch(); }
// Catalog entries may name the build feature they describe: "requires":
// "blueprints_and_tools" keeps them only when it is on, "!blueprints_and_tools"
// only when it is off. Entries without a value are always shown.
bool included(const QJsonValue &requirement) {
    if (requirement.isUndefined() || requirement.isNull()) return true;
    const QString value = requirement.toString();
    if (value == "blueprints_and_tools") return Features::blueprintsAndTools;
    if (value == "!blueprints_and_tools") return !Features::blueprintsAndTools;
    return false; // An unknown feature is never shown.
}
} // namespace
bool DocsLibrary::load(const QString &resource) {
    m_articles.clear();
    m_sources.clear();
    m_examples.clear();
    m_groupOrder.clear();
    m_groupDescriptions.clear();
    m_error.clear();
    auto fail = [this](const QString &message) {
        m_articles.clear();
        m_sources.clear();
        m_examples.clear();
        m_error = message;
        return false;
    };
    QFile file(resource);
    if (!file.open(QIODevice::ReadOnly))
        return fail("The local reference library could not be opened.");
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject() || doc.object()["format_version"].toInt() != 1)
        return fail("The local reference library has an unsupported format.");
    const auto data = doc.object();
    const auto sources = data["sources"].toObject();
    QSet<QString> omittedSources, omittedArticles;
    for (auto it = sources.begin(); it != sources.end(); ++it) {
        const auto o = it.value().toObject();
        if (!included(o["requires"])) {
            omittedSources.insert(it.key());
            continue;
        }
        const QString location = o["url"].toString();
        const bool local = location.startsWith("reference/");
        const QUrl url(location);
        if (!validId(it.key()) || o["label"].toString().isEmpty() ||
            (!local && (url.scheme() != "https" || url.host().isEmpty())))
            return fail("A reference source is invalid.");
        if (local && (!QRegularExpression("^reference/[A-Z_]+\\.md$").match(location).hasMatch() ||
                      !QFile::exists(":/docs/" + location)))
            return fail("A bundled reference is missing.");
        m_sources.insert(it.key(), DocsSource{it.key(), o["label"].toString(), location, local});
    }
    const auto related = data["related"].toObject();
    QSet<QString> ids;
    for (const auto &value : data["articles"].toArray()) {
        const auto o = value.toObject();
        if (!included(o["requires"])) {
            omittedArticles.insert(o["id"].toString());
            continue;
        }
        DocsArticle article;
        article.id = o["id"].toString();
        article.title = o["title"].toString();
        article.shortTitle = o["short"].toString();
        article.group = o["group"].toString();
        article.type = o["type"].toString();
        article.icon = o["icon"].toString();
        article.description = o["description"].toString();
        if (!Features::blueprintsAndTools) {
            // Wording for builds without Blueprints and Tool mode.
            const auto without = o["without_blueprints_and_tools"].toObject();
            article.title = without["title"].toString(article.title);
            article.shortTitle = without["short"].toString(article.shortTitle);
            article.description = without["description"].toString(article.description);
        }
        article.sources = strings(o["sources"]);
        article.related = strings(related[article.id]);
        article.sources.removeIf([&omittedSources](const QString &id) { return omittedSources.contains(id); });
        if (!validId(article.id) || ids.contains(article.id) || article.title.isEmpty() || article.group.isEmpty())
            return fail("An article identity is invalid.");
        ids.insert(article.id);
        QSet<QString> sections;
        for (const auto &v : o["sections"].toArray()) {
            const auto s = v.toArray();
            if (s.size() != 3 && !(s.size() == 4 && s[3].isObject()))
                return fail("An article section is invalid.");
            if (s.size() == 4 && !included(s[3].toObject()["requires"]))
                continue;
            DocsSection section{s[0].toString(), s[1].toString(), s[2].toString(), {}};
            if (!validId(section.id) || sections.contains(section.id) || section.title.isEmpty())
                return fail("An article section identity is invalid.");
            sections.insert(section.id);
            section.text = plainText(section.html);
            article.sections << section;
        }
        if (article.sections.isEmpty())
            return fail("An article has no content.");
        for (const auto &source : article.sources)
            if (!m_sources.contains(source))
                return fail("An article source is missing.");
        m_articles << article;
    }
    if (m_articles.isEmpty())
        return fail("The reference library is empty.");
    for (const auto &value : data["groups"].toArray()) {
        const auto o = value.toObject();
        const QString name = o["name"].toString();
        if (name.isEmpty() || m_groupOrder.contains(name))
            return fail("A subject is invalid.");
        m_groupOrder << name;
        m_groupDescriptions.insert(name, o["description"].toString());
    }
    // Reading order follows the subjects; articles keep their catalog order within one.
    std::stable_sort(m_articles.begin(), m_articles.end(), [this](const DocsArticle &a, const DocsArticle &b) {
        const auto rank = [this](const QString &group) {
            const int index = m_groupOrder.indexOf(group);
            return index < 0 ? int(m_groupOrder.size()) : index;
        };
        return rank(a.group) < rank(b.group);
    });
    for (auto &article : m_articles)
        article.related.removeIf([&](const QString &id) { return omittedArticles.contains(id) && !ids.contains(id); });
    for (const auto &article : m_articles)
        for (const auto &id : article.related)
            if (!ids.contains(id) || id == article.id)
                return fail("A related article link is invalid.");
    const auto examples = data["examples"].toObject();
    for (auto it = examples.begin(); it != examples.end(); ++it) {
        const auto o = it.value().toObject();
        const auto filename = o["filename"].toString();
        if (!validId(it.key()) || !QRegularExpression("^[a-z0-9-]+\\.(jsonl|csv)$").match(filename).hasMatch() ||
            o["content"].toString().isEmpty())
            return fail("A dataset example is invalid.");
        m_examples.insert(it.key(), DocsExample{it.key(), o["name"].toString(), filename, o["content"].toString()});
    }
    return true;
}
const DocsArticle *DocsLibrary::article(const QString &id) const {
    for (const auto &article : m_articles)
        if (article.id == id)
            return &article;
    return nullptr;
}
const DocsSource *DocsLibrary::source(const QString &id) const {
    auto it = m_sources.constFind(id);
    return it == m_sources.cend() ? nullptr : &it.value();
}
const DocsExample *DocsLibrary::example(const QString &id) const {
    auto it = m_examples.constFind(id);
    return it == m_examples.cend() ? nullptr : &it.value();
}
const DocsArticle *DocsLibrary::neighbor(const QString &id, int direction) const {
    for (int i = 0; i < m_articles.size(); ++i)
        if (m_articles[i].id == id) {
            const int next = i + (direction < 0 ? -1 : 1);
            return next >= 0 && next < m_articles.size() ? &m_articles[next] : nullptr;
        }
    return nullptr;
}
QStringList DocsLibrary::groups() const {
    QStringList result;
    for (const auto &group : m_groupOrder)
        for (const auto &a : m_articles)
            if (a.group == group) {
                result << group;
                break;
            }
    for (const auto &a : m_articles)
        if (!result.contains(a.group))
            result << a.group;
    return result;
}
QStringList DocsLibrary::types() const {
    QStringList result;
    for (const auto &a : m_articles)
        if (!result.contains(a.type))
            result << a.type;
    return result;
}
QString DocsLibrary::plainText(const QString &html) {
    QTextDocument doc;
    doc.setHtml(html);
    return doc.toPlainText().simplified();
}
QStringList DocsLibrary::terms(const QString &query) {
    auto words = query.toLower().simplified().split(' ', Qt::SkipEmptyParts);
    for (auto &word : words) {
        if (word == "oom" || word == "vram")
            word = "memory";
        else if (word == "finetuning" || word == "fine-tuning")
            word = "training";
        else if (word == "over-fitting")
            word = "overfitting";
    }
    return words;
}
QList<DocsMatch> DocsLibrary::search(const QString &query) const {
    const auto words = terms(query);
    QList<DocsMatch> result;
    if (words.isEmpty())
        return result;
    for (const auto &article : m_articles) {
        QString all = article.title + ' ' + article.shortTitle + ' ' + article.description + ' ' + article.group;
        for (const auto &s : article.sections)
            all += ' ' + s.title + ' ' + s.text;
        bool matches = true;
        for (const auto &word : words)
            if (!all.contains(word, Qt::CaseInsensitive)) {
                matches = false;
                break;
            }
        if (!matches)
            continue;
        int score = 0;
        for (const auto &word : words) {
            if ((article.title + ' ' + article.shortTitle).contains(word, Qt::CaseInsensitive))
                score += 12;
            if (article.description.contains(word, Qt::CaseInsensitive))
                score += 5;
        }
        const DocsSection *best = &article.sections.first();
        int bestScore = -1;
        for (const auto &s : article.sections) {
            int rank = 0;
            for (const auto &word : words) {
                if (s.title.contains(word, Qt::CaseInsensitive))
                    rank += 5;
                // Repeated mentions mark the section about a term, not one that names it in passing.
                rank += qMin(3, int(s.text.count(word, Qt::CaseInsensitive)));
            }
            if (rank > bestScore) {
                best = &s;
                bestScore = rank;
            }
        }
        const QString content = bestScore > 0 ? best->text : article.description;
        int matchAt = 0;
        for (const auto &word : words) {
            const int pos = content.indexOf(word, 0, Qt::CaseInsensitive);
            if (pos >= 0) {
                matchAt = pos;
                break;
            }
        }
        int start = qMax(0, matchAt - 55);
        if (start > 0) {
            const int space = content.lastIndexOf(' ', start);
            if (space >= 0)
                start = space + 1;
        }
        int end = qMin(int(content.size()), start + 210);
        if (end < content.size()) {
            const int space = content.lastIndexOf(' ', end);
            if (space > start + 100)
                end = space;
        }
        const QString snippet = (start ? QStringLiteral("…") : QString()) + content.mid(start, end - start) +
                                (end < content.size() ? QStringLiteral("…") : QString());
        result << DocsMatch{article.id, bestScore > 0 ? best->id : QString(), best->title, snippet, score + bestScore};
    }
    std::stable_sort(result.begin(), result.end(),
                     [](const DocsMatch &a, const DocsMatch &b) { return a.score > b.score; });
    return result;
}
QString DocsLibrary::highlight(const QString &text, const QStringList &words) {
    QList<QPair<int, int>> ranges;
    for (const auto &word : words) {
        if (word.isEmpty())
            continue;
        int offset = 0;
        while (offset < text.size()) {
            const int at = text.indexOf(word, offset, Qt::CaseInsensitive);
            if (at < 0)
                break;
            ranges << qMakePair(at, at + int(word.size()));
            offset = at + word.size();
        }
    }
    std::sort(ranges.begin(), ranges.end());
    QList<QPair<int, int>> merged;
    for (const auto &r : ranges) {
        if (!merged.isEmpty() && r.first <= merged.last().second)
            merged.last().second = qMax(merged.last().second, r.second);
        else
            merged << r;
    }
    QString result;
    int end = 0;
    for (const auto &r : merged) {
        result += text.mid(end, r.first - end).toHtmlEscaped() + "<b>" +
                  text.mid(r.first, r.second - r.first).toHtmlEscaped() + "</b>";
        end = r.second;
    }
    return result + text.mid(end).toHtmlEscaped();
}
QUrl DocsLibrary::articleLink(const QString &id, const QString &section) {
    QUrl url;
    url.setScheme("magnite-docs");
    url.setHost("article");
    url.setPath('/' + id);
    if (!section.isEmpty()) {
        QUrlQuery query;
        query.addQueryItem("section", section);
        url.setQuery(query);
    }
    return url;
}
bool DocsLibrary::parseArticleLink(const QUrl &link, QString *id, QString *section) {
    if (link.scheme() != "magnite-docs" || link.host() != "article" || !link.userInfo().isEmpty() || link.port() != -1)
        return false;
    const auto article = link.path().mid(1);
    const auto anchor = QUrlQuery(link).queryItemValue("section");
    if (!validId(article) || (!anchor.isEmpty() && !validId(anchor)))
        return false;
    *id = article;
    *section = anchor;
    return true;
}

QList<DocsMatch> DocsLibrary::backlinks(const QString &id) const {
    QList<DocsMatch> result;
    if (!article(id))
        return result;
    const QString target = "magnite-docs://article/" + id;
    for (const auto &other : m_articles) {
        if (other.id == id)
            continue;
        for (const auto &section : other.sections) {
            int at = section.html.indexOf(target);
            bool found = false;
            while (at >= 0 && !found) {
                const int after = at + target.size();
                found = after < section.html.size() && (section.html[after] == '"' || section.html[after] == '?');
                at = section.html.indexOf(target, after);
            }
            if (found) {
                DocsMatch match;
                match.articleId = other.id;
                match.sectionId = section.id;
                match.heading = section.title;
                result << match;
                break;
            }
        }
    }
    return result;
}
int DocsLibrary::readingMinutes(const QString &id) const {
    const auto *found = article(id);
    if (!found)
        return 0;
    int words = 0;
    for (const auto &section : found->sections)
        words += section.text.split(' ', Qt::SkipEmptyParts).size();
    return qMax(1, (words + 219) / 220);
}
