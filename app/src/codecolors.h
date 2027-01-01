#pragma once

#include "theme.h"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

// Colours for code in replies: comments, strings, numbers, keywords and called functions, read one line
// at a time. It is a light reader, not a parser: an unknown language is left in the plain text colour.
namespace CodeColors {

struct Span { int from, length; QString color; };
// What a line leaves open for the next one: the text that closes a comment or a long string.
struct State { QString closes; bool comment = false; };

struct Language {
    QStringList lineComments;
    QString blockOpen, blockClose;
    QSet<QString> keywords;
    QString quotes;
    bool tripleQuotes = false, anyCase = false;
};

inline const Language *find(const QString &name) {
    static const auto words = [](const char *list) {
        const QStringList all = QString::fromLatin1(list).split(QLatin1Char(' '));
        return QSet<QString>(all.cbegin(), all.cend());
    };
    static const Language python{{"#"}, {}, {}, words("and as assert async await break class continue def del elif else except False finally for from global if import in is lambda match None nonlocal not or pass raise return self True try while with yield"), "\"'", true};
    static const Language shell{{"#"}, {}, {}, words("if then else elif fi for while do done case esac in function return export local echo cd exit set source sudo"), "\"'"};
    static const Language data{{"#"}, {}, {}, words("true false null yes no on off"), "\"'"};
    static const Language json{{"//"}, "/*", "*/", words("true false null"), "\""};
    static const Language sql{{"--"}, "/*", "*/", words("select from where and or not in is null as join left right inner outer full on group by order having limit offset insert into values update set delete create table drop alter index primary key foreign references distinct union all case when then else end exists between like asc desc with"), "'\"", false, true};
    static const Language braces{{"//"}, "/*", "*/",
        words("abstract as async await auto bool boolean break case catch char class const constexpr continue default defer delete do double else enum export extends extern false final finally float fn for from func function go if impl implements import in include inline instanceof int interface let long match mod mut namespace new nil null nullptr number of override package private protected pub public readonly return self short signed sizeof static string struct super switch template this throw throws trait true try type typedef typeof undefined union unsafe unsigned use using var virtual void volatile where while yield"),
        "\"'`"};
    static const QHash<QString, const Language *> byName = [] {
        QHash<QString, const Language *> map;
        const auto add = [&map](const Language &language, const char *names) {
            for (const QString &name : QString::fromLatin1(names).split(QLatin1Char(' '))) map.insert(name, &language);
        };
        add(python, "python py python3 gdscript");
        add(shell, "bash sh shell zsh console dockerfile makefile powershell");
        add(data, "yaml yml toml ini conf r ruby rb perl");
        add(json, "json jsonc json5");
        add(sql, "sql sqlite postgresql mysql");
        add(braces, "c cpp c++ cc h hpp java js javascript jsx ts typescript tsx go golang rust rs cs csharp c# kotlin swift php dart scala css scss glsl");
        return map;
    }();
    return byName.value(name.toLower(), nullptr);
}

inline QList<Span> line(const QString &text, const QString &languageName, State &state) {
    QList<Span> spans;
    const Language *language = find(languageName);
    if (!language) return spans;
    const auto add = [&spans](int from, int to, const QString &color) { if (to > from) spans.append({from, to - from, color}); };
    const int size = int(text.size());
    int i = 0;
    if (!state.closes.isEmpty()) {
        const int close = int(text.indexOf(state.closes));
        const int end = close < 0 ? size : close + int(state.closes.size());
        add(0, end, state.comment ? Theme::syntaxComment() : Theme::syntaxString());
        if (close < 0) return spans;
        state = {};
        i = end;
    }
    while (i < size) {
        const QChar c = text.at(i);
        bool comment = false;
        for (const QString &mark : language->lineComments)
            // "#" starts a comment only at a word's start, so "$#" and "a#b" stay code.
            comment |= text.mid(i, mark.size()) == mark && (mark != "#" || i == 0 || text.at(i - 1).isSpace());
        if (comment) {
            add(i, size, Theme::syntaxComment());
            return spans;
        }
        if (!language->blockOpen.isEmpty() && text.mid(i, language->blockOpen.size()) == language->blockOpen) {
            const int close = int(text.indexOf(language->blockClose, i + language->blockOpen.size()));
            const int end = close < 0 ? size : close + int(language->blockClose.size());
            add(i, end, Theme::syntaxComment());
            if (close < 0) state = {language->blockClose, true};
            i = end;
        } else if (language->quotes.contains(c)) {
            const QString triple(3, c);
            if (language->tripleQuotes && text.mid(i, 3) == triple) {
                const int close = int(text.indexOf(triple, i + 3));
                const int end = close < 0 ? size : close + 3;
                add(i, end, Theme::syntaxString());
                if (close < 0) state = {triple, false};
                i = end;
                continue;
            }
            int end = i + 1;
            while (end < size && text.at(end) != c) end += text.at(end) == QLatin1Char('\\') ? 2 : 1;
            // A lone quote mark (a Rust lifetime, an apostrophe) is not a string.
            if (end >= size && c == QLatin1Char('\'')) { ++i; continue; }
            end = qMin(end + 1, size);
            add(i, end, Theme::syntaxString());
            i = end;
        } else if (c.isDigit()) {
            int end = i + 1;
            while (end < size && (text.at(end).isLetterOrNumber() || text.at(end) == QLatin1Char('.') || text.at(end) == QLatin1Char('_'))) ++end;
            add(i, end, Theme::syntaxNumber());
            i = end;
        } else if (c.isLetter() || c == QLatin1Char('_')) {
            int end = i + 1;
            while (end < size && (text.at(end).isLetterOrNumber() || text.at(end) == QLatin1Char('_'))) ++end;
            const QString word = text.mid(i, end - i);
            if (language->keywords.contains(language->anyCase ? word.toLower() : word)) add(i, end, Theme::syntaxKeyword());
            else if (end < size && text.at(end) == QLatin1Char('(')) add(i, end, Theme::syntaxFunction());
            i = end;
        } else {
            ++i;
        }
    }
    return spans;
}

} // namespace CodeColors
