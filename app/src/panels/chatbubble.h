#pragma once

#include "reasoning.h"

#include <QElapsedTimer>
#include <QFrame>
#include <QPointer>

#include <QSize>
#include <QString>
#include <memory>

class QLabel;
class LiveReply;
class PulseDot;
class QPushButton;
class QTimer;
class ReplyPace;
class ReplyView;

// A single chat bubble — user (right-aligned, surface-fill-hover) or assistant
// (left-aligned, no fill). While a reply streams, its text appears at a steady pace with the newest words fading
// in, whatever bursts it arrives in; text() is always everything received.
// An assistant reply that carries <think>…</think> shows the thinking behind a collapsible
// "Thought for 4s" header above the answer; text() still returns the whole reply, tags included.
class ChatBubble : public QFrame {
    Q_OBJECT

public:
    enum Role { User, Assistant };

    explicit ChatBubble(Role role, const QString &text, QWidget *parent = nullptr);
    ~ChatBubble() override;

    Role role() const { return m_role; }
    QString text() const { return m_text; }
    // The reply without its thinking (what Copy puts on the clipboard).
    QString answerText() const { return m_parsed.answer; }
    bool hasThinking() const { return m_showHeader; }
    bool thinkingExpanded() const { return m_thinkExpanded; }
    QString thinkingHeader() const;

    void setText(const QString &text);
    // Size the bubble against `reference`'s width instead of its parent's (a row that wraps
    // the bubble would otherwise make it narrower than the chat area it belongs to).
    void setWidthReference(QWidget *reference);
    // True while the reply is still being generated: an unclosed <think> then reads "Thinking…";
    // once false it is a finished (or stopped) thought. What is not shown yet still comes in, quickly.
    void setStreaming(bool streaming);
    // Shows everything received at once (Stop).
    void showAll();
    // Every received character is on screen and the reply has its final form.
    bool settled() const { return !m_live; }
    // Opens or closes this bubble's thinking. Clicking the header also remembers the choice for later replies.
    void setThinkingExpanded(bool expanded);

signals:
    void grew();   // a streaming reply was laid out again

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    // Deterministic size of the thinking header, thinking and answer at the current font: wraps by
    // word at the bubble's maximum width and returns the bubble size. With `apply` it also places
    // the three parts. Layout engine independent — no heightForWidth coupling.
    QSize layoutParts(bool apply);
    void remeasure();
    void refresh();           // re-reads m_text: splits thinking from answer, fills the labels, resizes
    void frame();             // one step of the streaming animation
    void endLive();
    int innerLimit() const;   // the widest the text may be

    QPushButton *m_thinkToggle = nullptr;   // assistant bubbles only; hidden without thinking
    QLabel *m_thinkText = nullptr;
    Reasoning::Parsed m_parsed;             // of all the text
    Reasoning::Parsed m_shown;              // of the part on screen
    bool m_showHeader = false;
    bool m_streaming = false;
    bool m_thinkExpanded = false;
    QElapsedTimer m_clock;                  // started for a bubble that is created empty (a reply about to stream)
    qint64 m_thinkMs = -1;

    Role m_role;
    QString m_text;
    QWidget *m_content;               // one of the two below: what the answer or message is shown in
    ReplyView *m_reply = nullptr;     // assistant bubbles
    QLabel *m_message = nullptr;      // user bubbles
    LiveReply *m_live = nullptr;      // in m_reply's place while the reply streams
    PulseDot *m_dot = nullptr;        // until there is something to read
    QTimer *m_frame = nullptr;
    QElapsedTimer m_sinceFrame;
    std::unique_ptr<ReplyPace> m_pace;
    qsizetype m_shownLength = 0;
    QPointer<QWidget> m_reference;
};