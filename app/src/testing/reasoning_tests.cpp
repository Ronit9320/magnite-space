#include "reasoning_tests.h"

#include "../markdown_text.h"
#include "../reasoning.h"

#include <QRandomGenerator>
#include <QTextBlock>
#include <QTextDocument>

#include <cstdio>

int runReasoningCheck() {
    int failures = 0;
    auto check = [&failures](bool ok, const char *message) {
        fprintf(stderr, "%s %s\n", ok ? "PASS" : "FAIL", message);
        if (!ok) ++failures;
    };

    {
        const auto p = Reasoning::parse("plain answer\nsecond line");
        check(!p.hasThinking && !p.open && p.answer == "plain answer\nsecond line", "text without tags is all answer");
    }
    {
        const auto p = Reasoning::parse("<think>\nOkay, a greeting.\n</think>\n\nHello! How can I help?");
        check(p.hasThinking && !p.open && p.thinking == "Okay, a greeting." && p.answer == "Hello! How can I help?",
              "a closed block splits into thinking and answer");
    }
    {
        const auto p = Reasoning::parse("<think>\nStill working it out");
        check(p.hasThinking && p.open && p.thinking == "Still working it out" && p.answer.isEmpty(),
              "an open block is all thinking and has no answer yet");
    }
    {
        const auto p = Reasoning::parse("<think>\nStill working</thi");
        check(p.open && p.thinking == "Still working", "a closing tag cut mid-stream is not shown as thinking");
    }
    {
        const auto p = Reasoning::parse("<thi");
        check(p.open && !p.hasThinking && p.answer.isEmpty(), "a half-written opening tag shows nothing");
        const auto q = Reasoning::parse("<b>bold</b> html");
        check(!q.open && q.answer == "<b>bold</b> html", "other text starting with < is just an answer");
    }
    {
        const auto p = Reasoning::parse("Let me think about this.\n</think>\nThe answer is 4.");
        check(p.hasThinking && !p.open && p.thinking == "Let me think about this." && p.answer == "The answer is 4.",
              "a reply with only the closing tag (template opened the block) splits the same way");
    }
    {
        const auto p = Reasoning::parse("<think>\n\n</think>\n\nJust the answer.");
        check(!p.hasThinking && !p.open && p.answer == "Just the answer.", "an empty block (thinking switched off) leaves only the answer");
    }
    {
        const auto p = Reasoning::parse("<think>\nthought</think>\n    indented code\nnext");
        check(p.answer == "    indented code\nnext", "the answer keeps its own indentation");
    }
    {
        const auto p = Reasoning::parse("  \n<think>x</think>done");
        check(p.hasThinking && p.thinking == "x" && p.answer == "done", "leading whitespace before the block is ignored");
    }
    {
        const auto p = Reasoning::parse("");
        check(!p.hasThinking && !p.open && p.answer.isEmpty(), "empty text parses to nothing");
    }

    check(Reasoning::answerOnly("hi there") == "hi there", "history: text without tags is sent unchanged");
    check(Reasoning::answerOnly("<think>a</think>\n\nanswer") == "answer", "history: thinking is dropped");
    check(Reasoning::answerOnly("a\n</think>answer") == "answer", "history: closing-tag-only thinking is dropped");
    check(Reasoning::answerOnly("<think>cut off while thinking") == "<think>cut off while thinking",
          "history: a reply with no answer is kept rather than sent empty");

    check(MarkdownText::prepare("one line") == "one line", "markdown: a single line is untouched");
    check(MarkdownText::prepare("a\nb") == QString("a") + MarkdownText::kLineBreak + "  \nb", "markdown: a single newline becomes a marked line break");
    check(MarkdownText::prepare("a  \nb") == QString("a") + MarkdownText::kLineBreak + "  \nb", "markdown: a line already ending in a break is not doubled");
    check(MarkdownText::prepare("a\n\nb") == "a\n\nb", "markdown: a blank line between paragraphs is kept");
    check(MarkdownText::prepare("a\n\n\n\nb") == "a\n\nb", "markdown: several blank lines count as one gap");
    check(MarkdownText::prepare("- x\n\n- y") == "- x\n\n- y", "markdown: a blank line inside a list does not split the list");
    check(MarkdownText::prepare("- x\n\nNext") == "- x\n\nNext", "markdown: a paragraph after a list is set apart");
    check(MarkdownText::prepare("```\nx\n\ny\n```\nz") == "```\nx\n\ny\n```\nz", "markdown: code fences stay exactly as written");
    check(MarkdownText::prepare("a <b>x</b>") == "a \\<b>x\\</b>", "markdown: raw HTML tags are escaped so they show literally");
    check(MarkdownText::prepare("use `a<b` here") == "use `a<b` here", "markdown: inline code is left alone");
    check(MarkdownText::prepare("end\n\n") == "end\n\n", "markdown: trailing blank lines add no gap");

    // A reply may name any file or address. Nothing it contains may make the app open one.
    const auto opens = [](const QString &reply) {
        MarkdownText::detail::ClosedDocument document;
        document.setMarkdown(MarkdownText::prepare(reply));
        document.setTextWidth(400);
        document.size();
        if (document.asked) return true;
        for (QTextBlock block = document.begin(); block.isValid(); block = block.next())
            for (auto it = block.begin(); !it.atEnd(); ++it)
                if (it.fragment().charFormat().isImageFormat()) return true;
        return false;
    };
    const auto shows = [](const QString &reply) {
        QTextDocument document;
        document.setMarkdown(MarkdownText::prepare(reply));
        return document.toPlainText();
    };
    check(MarkdownText::prepare("See ![a cat](//host/share/x.png).") == "See [a cat](//host/share/x.png).",
          "markdown: an image becomes a link with its description");
    check(MarkdownText::prepare("![](x.png)") == "[image](x.png)", "markdown: an image without a description is still named");
    check(shows("vec![1, 2] and a < b") == "vec![1, 2] and a < b", "markdown: ordinary text with ![ or < reads as written");
    check(shows("```rust\nlet v = vec![<T>];\n```").trimmed() == "let v = vec![<T>];", "markdown: code with ![ and < reads as written");
    check(shows("`![x](y)` and `` a`<b> ``") == "![x](y) and a`<b>", "markdown: inline code keeps image and HTML syntax");
    check(shows("<b>x</b> \\<i>") == "<b>x</b> <i>", "markdown: HTML shows as typed, escaped or not");
    {
        MarkdownText::detail::ClosedDocument raw;
        raw.setMarkdown("![a](//host/share/x.png)");
        raw.setTextWidth(400);
        raw.size();
        check(raw.asked > 0, "markdown: Qt does open an image it is given unprepared (so the checks below can fail)");
    }
    const char *hostile[] = {
        "![a](//host/share/x.png)", "[![a](//host/x.png)](https://example.com)", "![a][r]\n\n[r]: //host/share/x.png",
        "![r]\n\n[r]: //host/share/x.png", "![a\nb](//host/x.png)", "![a [b] c](//host/x.png)", "\\\\![a](//host/x.png)",
        "\\\\<img src=\"//host/x.png\">", "one ` then <img src='//host/x.png'>", "`a\nb` <img src=//host/x.png> `c`",
        "```` \n```\n````\n![a](//host/x.png)", "~~~\n```\n~~~\n![a](//host/x.png)", "```inline``` \n![a](//host/x.png)\n```",
        "```\ncode\n``` not a close\n```\n<img src=//host/x.png>", "    ```\n![a](//host/x.png)\n    ```",
        "<link rel=stylesheet href=//host/x.css>", "<p style=\"background:url(//host/x.png)\">hi</p>", "<\nimg src=//host/x.png>",
        "| a |\n|---|\n| ![a](//host/x.png) |", "> - ![a](//host/x.png)", "&#33;[a](//host/x.png)", "!\\[a](//host/x.png)",
    };
    for (const char *reply : hostile) check(!opens(reply), qPrintable("markdown: opens nothing for " + QString(reply).simplified()));
    const QStringList parts{"![", "]", "(", ")", "[", "`", "```", "~~~", "\n", "\n\n", "<img src=//host/x.png>", "<", ">", "\\", "a", " ",
                            "//host/x.png", "![a](//host/x.png)", "[r]: //host/y.png\n", "![r]", "    ", "- ", "> ", "|", "<!--", "-->"};
    QRandomGenerator random(20261225);
    int opened = 0;
    for (int round = 0; round < 20000; ++round) {
        QString reply;
        for (int n = random.bounded(2, 14); n > 0; --n) reply += parts.at(random.bounded(int(parts.size())));
        if (opens(reply) && opened++ < 3) fprintf(stderr, "opened by: %s\n", reply.toUtf8().toPercentEncoding().constData());
    }
    check(opened == 0, "markdown: 20,000 jumbled replies open nothing");

    fprintf(stderr, "[reasoning-check] %d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
