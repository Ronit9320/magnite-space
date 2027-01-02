#pragma once

#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QUrl>
#include <QVariant>

// Model replies are Markdown (**bold**, lists, `code`). ReplyView renders them with Qt's Markdown
// support; prepare() adjusts the text first so it reads the way a chat reply should.
namespace MarkdownText {

namespace detail {
// The code fence a line opens or closes: its character and length, as CommonMark reads it, except that any
// indent is accepted, since replies often indent a fence inside a list.
struct Fence {
    QChar mark;
    int length = 0;
    bool bare = false;   // nothing after the marks: only such a line can close a fence
};

inline Fence fence(const QString &line) {
    const QString t = line.trimmed();
    if (!t.startsWith(QLatin1String("```")) && !t.startsWith(QLatin1String("~~~"))) return {};
    Fence f{t.at(0)};
    while (f.length < t.size() && t.at(f.length) == f.mark) ++f.length;
    const QString rest = t.mid(f.length);
    if (f.mark == QLatin1Char('`') && rest.contains(QLatin1Char('`'))) return {};   // ```code``` on one line
    f.bare = rest.trimmed().isEmpty();
    return f;
}

inline int runLength(const QString &line, int from) {
    int to = from;
    while (to < line.size() && line.at(to) == line.at(from)) ++to;
    return to - from;
}

// Where inline code opened by `run` backticks ends: after the next run of exactly as many, or -1.
inline int codeEnd(const QString &line, int from, int run) {
    for (int i = from; i < line.size();) {
        const int length = line.at(i) == QLatin1Char('`') ? runLength(line, i) : 0;
        if (length == run) return i + length;
        i += qMax(1, length);
    }
    return -1;
}

// Whether a line starts a block of its own (list item, heading, quote, rule, table row) instead of going on
// with the sentence above it.
inline bool startsBlock(const QString &line) {
    static const QRegularExpression block(QStringLiteral("^\\s*([-*+]\\s|\\d+[.)]\\s|#{1,6}\\s|>|={2,}\\s*$|-{2,}\\s*$|[*_]{3,}\\s*$)"));
    return line.contains(QLatin1Char('|')) || block.match(line).hasMatch();
}

// Raw HTML in a reply is shown as typed, not rendered: "\<" is a literal "<" in Markdown. An image becomes a
// link with its description, because showing it would open whatever file or address the reply names.
// Inline code is left alone (nothing in it is interpreted).
inline QString neutralize(const QString &line) {
    static const QRegularExpression image(QStringLiteral("!\\[([^\\[\\]]*)\\]\\("));
    if (!line.contains(QLatin1Char('<')) && !line.contains(QLatin1String("!["))) return line;
    QString out;
    for (int i = 0; i < line.size();) {
        const QChar c = line.at(i);
        if (c == QLatin1Char('\\') && i + 1 < line.size()) {   // An escaped character is already literal.
            out += line.mid(i, 2);
            i += 2;
        } else if (c == QLatin1Char('`')) {
            const int run = runLength(line, i);
            const int end = codeEnd(line, i + run, run);
            const int length = (end < 0 ? i + run : end) - i;   // Without an end they are just backticks.
            out += line.mid(i, length);
            i += length;
        } else if (c == QLatin1Char('<')) {
            const QChar next = i + 1 < line.size() ? line.at(i + 1) : QChar();
            const bool tag = next.isLetter() || next == QLatin1Char('/') || next == QLatin1Char('!') || next == QLatin1Char('?');
            out += tag ? QStringLiteral("\\<") : QString(c);
            ++i;
        } else if (c == QLatin1Char('!') && i + 1 < line.size() && line.at(i + 1) == QLatin1Char('[')) {
            const auto match = image.match(line, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (match.hasMatch()) {
                const QString alt = match.captured(1).trimmed();
                out += QLatin1Char('[') + (alt.isEmpty() ? QStringLiteral("image") : alt) + QLatin1String("](");
                i = int(match.capturedEnd());
            } else {
                out += c;
                ++i;
            }
        } else {
            out += c;
            ++i;
        }
    }
    return out;
}

// Reads Markdown without ever opening what it names.
class ClosedDocument : public QTextDocument {
public:
    int asked = 0;

protected:
    QVariant loadResource(int, const QUrl &) override {
        ++asked;
        return QVariant(QByteArray());
    }
};

// Whether Qt would still find HTML or an image in the text: the final word is its own Markdown reader's.
inline bool interpretsMarkup(const QString &markdown) {
    if (!markdown.contains(QLatin1Char('<')) && !markdown.contains(QLatin1String("!["))) return false;
    ClosedDocument shown, plain;
    shown.setMarkdown(markdown);
    plain.setMarkdown(markdown, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) | QTextDocument::MarkdownNoHTML);
    if (shown.asked || shown.toPlainText() != plain.toPlainText()) return true;
    for (QTextBlock block = shown.begin(); block.isValid(); block = block.next())
        for (auto it = block.begin(); !it.atEnd(); ++it)
            if (it.fragment().charFormat().isImageFormat()) return true;
    return false;
}
} // namespace detail

// Ends a line that a plain line break follows. Qt's reader gives each such line a paragraph of its own, as after
// a blank line; ReplyView finds this mark and joins them again. (A kind of space, so "**Note:**" before it still
// reads as bold.)
inline constexpr QChar kLineBreak{0x200A};

// - single newlines become line breaks (Markdown would join them into one line);
// - several blank lines count as one (the reply's layout spaces its paragraphs);
// - two code blocks that touch are kept apart;
// - raw HTML tags are shown literally, and images as links: a reply never opens a file or an address.
// Code fences are left exactly as they are.
inline QString prepare(const QString &text) {
    QStringList lines = text.split(QLatin1Char('\n'));
    QStringList out;
    detail::Fence open;
    int closed = -1;   // the line in `out` that closed the last code block
    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines.at(i);
        const detail::Fence mark = detail::fence(line);
        if (open.length) {
            if (mark.bare && mark.mark == open.mark && mark.length >= open.length) {
                open = {};
                closed = int(out.size());
            }
            out << line;
            continue;
        }
        if (mark.length) {
            // Two code blocks with nothing between them would read as one: an empty paragraph parts them.
            int before = int(out.size()) - 1;
            while (before >= 0 && out.at(before).trimmed().isEmpty()) --before;
            if (closed >= 0 && before == closed) out << QString() << QStringLiteral("&nbsp;") << QString();
            open = mark;
            out << line;
            continue;
        }
        if (line.trimmed().isEmpty()) {
            // A run of blank lines after a text line, with more text after it.
            int next = i;
            while (next < lines.size() && lines.at(next).trimmed().isEmpty()) ++next;
            if (i > 0 && !lines.at(i - 1).trimmed().isEmpty() && next < lines.size()) {
                out << QString();
                i = next - 1;
            } else {
                out << line;
            }
            continue;
        }
        QString prepared = detail::neutralize(line);
        if (i + 1 < lines.size() && !lines.at(i + 1).trimmed().isEmpty() && !detail::fence(lines.at(i + 1)).length) {
            static const QRegularExpression heading(QStringLiteral("^\\s*#{1,6}\\s"));
            const bool goesOn = !detail::startsBlock(lines.at(i + 1)) && !line.contains(QLatin1Char('|')) && !heading.match(line).hasMatch();
            if (goesOn) {
                while (prepared.endsWith(QLatin1Char(' '))) prepared.chop(1);
                prepared += kLineBreak;
            }
            if (!prepared.endsWith(QLatin1String("  "))) prepared += QLatin1String("  ");
        }
        out << prepared;
    }
    QString result = out.join(QLatin1Char('\n'));
    if (detail::interpretsMarkup(result)) {
        // Something unusual got through, such as an image split over lines. Without "<" and "![" there is
        // no way to write HTML or an image, so both become character codes, even inside code.
        result.replace(QLatin1Char('<'), QLatin1String("&lt;"));
        result.replace(QLatin1String("!["), QLatin1String("&#33;["));
    }
    return result;
}

// The same reply cut off in the middle: what would flicker until its other half arrives is left out or closed.
// "**bold te" reads as bold from the start, a link shows its text before its address is there, and a line that so
// far holds only a list, heading or fence mark waits.
inline QString whileWriting(QString text) {
    detail::Fence open;
    qsizetype last = 0;   // where the line still being written starts
    for (qsizetype at = 0; at < text.size();) {
        qsizetype end = text.indexOf(QLatin1Char('\n'), at);
        const bool whole = end >= 0;
        if (!whole) end = text.size();
        const QString line = text.mid(at, end - at);
        const detail::Fence mark = detail::fence(line);
        if (open.length) {
            if (mark.bare && mark.mark == open.mark && mark.length >= open.length) open = {};
        } else if (mark.length) {
            if (!whole) return text.left(at);   // its language is still coming
            open = mark;
        }
        at = end + 1;
        if (whole) last = at;
    }
    if (open.length) {
        static const QRegularExpression closing(QStringLiteral("^\\s*[`~]{1,2}$"));
        return closing.match(text.mid(last)).hasMatch() ? text.left(last) : text;
    }
    static const QRegularExpression onlyMark(QStringLiteral("^\\s*([-*+=_>]+|#{1,6}|\\d{1,3}[.)]?|[`~]{1,2})\\s*$"));
    if (last < text.size() && onlyMark.match(text.mid(last)).hasMatch()) return text.left(last);

    QString tail = text.mid(last);
    static const QRegularExpression link(QStringLiteral("(?<![\\w\\]])\\[([^\\[\\]\\n]*)(\\]\\([^()\\n]*|\\])?$"));
    bool bold = false;
    int code = 0;   // the length of the backtick run that is still open
    for (int i = 0; i < tail.size();) {
        const QChar c = tail.at(i);
        if (c == QLatin1Char('\\') && !code) { i += 2; continue; }
        const int run = c == QLatin1Char('`') || c == QLatin1Char('*') ? detail::runLength(tail, i) : 1;
        if (c == QLatin1Char('`')) {
            if (i + run == tail.size() && run != code) { tail.chop(run); break; }   // may still grow
            if (!code) code = detail::codeEnd(tail, i + run, run) < 0 ? run : 0;
            if (!code) { i = detail::codeEnd(tail, i + run, run); continue; }
        } else if (c == QLatin1Char('*') && !code) {
            if (i + run == tail.size() && !(bold && run == 2)) { tail.chop(run); break; }
            if (run == 2) bold = !bold;
        }
        i += run;
    }
    if (!code)
        if (const auto match = link.match(tail); match.hasMatch()) tail = tail.left(match.capturedStart()) + (match.captured(1).size() > 1 ? match.captured(1) : QString());
    if (code || bold) {
        while (!tail.isEmpty() && tail.back().isSpace()) tail.chop(1);
        if (code) tail += QString(code, QLatin1Char('`'));
        if (bold) tail += QLatin1String("**");
    }
    return text.left(last) + tail;
}

} // namespace MarkdownText
