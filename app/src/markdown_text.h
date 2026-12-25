#pragma once

#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QUrl>
#include <QVariant>

// Model replies are Markdown (**bold**, lists, `code`). The bubble renders them with Qt's Markdown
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

inline bool isListItem(const QString &line) {
    static const QRegularExpression item(QStringLiteral("^\\s*([-*+]|\\d+[.)])\\s"));
    return item.match(line).hasMatch();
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

// - single newlines become line breaks (Markdown would join them into one line);
// - a blank line between paragraphs keeps one line of space (Qt draws no paragraph gap);
// - raw HTML tags are shown literally, and images as links: a reply never opens a file or an address.
// Code fences are left exactly as they are.
inline QString prepare(const QString &text) {
    QStringList lines = text.split(QLatin1Char('\n'));
    QStringList out;
    detail::Fence open;
    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines.at(i);
        const detail::Fence mark = detail::fence(line);
        if (open.length) {
            if (mark.bare && mark.mark == open.mark && mark.length >= open.length) open = {};
            out << line;
            continue;
        }
        if (mark.length) {
            open = mark;
            out << line;
            continue;
        }
        if (line.trimmed().isEmpty()) {
            // A run of blank lines after a text line, with more text after it.
            int next = i;
            while (next < lines.size() && lines.at(next).trimmed().isEmpty()) ++next;
            if (i > 0 && !lines.at(i - 1).trimmed().isEmpty() && next < lines.size()) {
                const bool looseList = detail::isListItem(lines.at(i - 1)) && detail::isListItem(lines.at(next));
                out << QString();
                if (!looseList) out << QStringLiteral("&nbsp;") << QString();
                i = next - 1;
            } else {
                out << line;
            }
            continue;
        }
        QString prepared = detail::neutralize(line);
        if (i + 1 < lines.size() && !lines.at(i + 1).trimmed().isEmpty() && !detail::fence(lines.at(i + 1)).length &&
            !prepared.endsWith(QLatin1String("  ")))
            prepared += QLatin1String("  ");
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

} // namespace MarkdownText
