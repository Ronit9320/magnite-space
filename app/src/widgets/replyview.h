#pragma once

#include <QList>
#include <QString>
#include <QTextBrowser>

class QPushButton;

// A model's reply: Markdown laid out for reading (headings, spaced paragraphs and lists, tables, quotes,
// code in outlined cards with the language and a Copy button). The whole reply is one document, so text
// can be selected across it. It never scrolls: its owner gives it the height layoutFor() returns.
// Nothing a reply names is opened on its own; a web link opens in the browser when it is clicked.
class ReplyView : public QTextBrowser {
    Q_OBJECT

public:
    explicit ReplyView(QWidget *parent = nullptr);

    void setReply(const QString &text);
    // The newest words of a reply still being written, from its end backwards, and how far each has come in
    // (0 to 1). Colour only: the layout stays as it is.
    struct Faded { int length; qreal shown; };
    void fadeEnd(const QList<Faded> &spans);
    // The space between two parts of one reply, as it is when they are laid out together.
    static int gap(const ReplyView &above, const ReplyView &below);
    // The height up to where that space starts, in fractions of a pixel, once it is laid out.
    qreal flowHeight() const;
    // Lays the reply out at this width and returns the height it needs.
    int layoutFor(int width);
    // The text of each code card, top to bottom (what its Copy button copies).
    QStringList codeTexts() const;

signals:
    void restyled();   // the theme or text size changed: the height may differ

protected:
    void paintEvent(QPaintEvent *event) override;
    void changeEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    QVariant loadResource(int type, const QUrl &name) override;

private:
    struct CodeCard {
        int first = 0, last = 0;   // block numbers
        QString language, text;
        QRectF rect;
        QPushButton *copy = nullptr;
    };
    void build();
    void joinLines();
    void styleBlocks();
    void styleTables();
    void highlight(const CodeCard &card);
    void placeCards();
    void takeListMarkers();

    QString m_reply;
    bool m_faded = false;
    bool m_building = false;
    int m_width = 0;
    QList<CodeCard> m_cards;
    QList<QPushButton *> m_copyButtons;   // reused from one build to the next, so a click while streaming still lands
    struct Marker {
        int block = 0;
        QString text;      // "3.", or empty for a bullet
        int task = 0;      // a task list's box: 1 open, 2 done
        QPointF at;        // the middle of the item's first line, where its text starts
    };
    void paintMarker(QPainter &painter, const Marker &marker) const;
    QList<Marker> m_markers;   // drawn here rather than by Qt, whose bullets crowd the text
    QList<QRectF> m_inlineCode, m_quotes;
    QList<int> m_rules;        // block numbers of the divider lines
};
