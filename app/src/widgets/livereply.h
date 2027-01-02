#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QString>
#include <QWidget>

class ReplyView;

// How many characters of a streamed reply to show next. Text arrives in bursts; it is shown at a steady pace
// that follows the speed it comes in, a fraction of a second behind. No widgets or clocks, so it can be tested.
class ReplyPace {
public:
    // The characters to add after `ms` with `waiting` still to show. `ending`: nothing more will come.
    int next(double ms, int waiting, bool ending);
    void reset() { m_rate = m_carry = 0; }

private:
    double m_rate = 0;    // characters per ms, eased so that a burst does not show as one
    double m_carry = 0;
};

// A reply while it is being written. Finished paragraphs are kept as they are and only the last one is laid out
// again, so a long reply costs no more per frame than a short one; new words fade in. It is spaced exactly as
// ReplyView spaces the whole reply, which takes over when the reply is done.
class LiveReply : public QWidget {
    Q_OBJECT

public:
    explicit LiveReply(QWidget *parent = nullptr);

    void setReply(const QString &text, bool fade);
    // Lays the reply out at this width and returns the height it needs.
    int layoutFor(int width);
    // Moves the fade of the newest words on; false once every word is fully shown.
    bool advanceFade();
    int parts() const { return int(m_parts.size()); }
    QList<ReplyView *> views() const { return m_parts; }

    // Where the last paragraph of `text` starts, when everything before it can no longer change; else 0.
    static int settledUpTo(const QString &text);

private:
    struct Fresh { int length; qint64 born; };
    ReplyView *addPart();
    void applyFade();

    QList<ReplyView *> m_parts;   // the last one is still being written
    QList<qreal> m_heights;       // of the finished parts, at m_width
    int m_width = 0;
    QString m_text;
    int m_settled = 0;            // how much of m_text the finished parts hold
    int m_tailLength = 0;
    QList<Fresh> m_fresh;
    QElapsedTimer m_clock;
};
