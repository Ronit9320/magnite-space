#pragma once
#include "searchindex.h"

#include <QFrame>
#include <QPointer>

class QButtonGroup;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

// The title bar's search, open: its input inside the search field, the results card (at least 640 px wide) just
// below it, centred on the field. A kind filter
// (Tab / Shift Tab), results grouped by kind with the match emphasised, footer hints.
// Up/Down move, Enter opens, Esc closes and gives focus back to where it was.
class SearchPalette : public QFrame {
    Q_OBJECT
public:
    SearchPalette(SearchIndex *index, QWidget *anchor);
    void open();
    void close();
    // Re-runs the query (after the index changed while open).
    void refresh();
    QString kindFilter() const { return m_kind; }
    QString text() const;
    // The rows on screen, in order (tests).
    QList<SearchHit> shownHits() const { return m_hits; }
    int currentRow() const { return m_current; }

signals:
    void aboutToOpen();   // providers refresh their items
    void chosen(const SearchItem &item);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void render();
    void place();
    void setCurrent(int row);
    void choose(int row);
    void stepKind(int step);
    QPointer<QWidget> m_anchor;
    QPointer<QWidget> m_returnFocus;
    SearchIndex *m_index;
    QHBoxLayout *m_inputLine;   // holds the input over the field; its left margin is how far the card sticks out
    QLineEdit *m_input;
    QButtonGroup *m_kinds;
    QFrame *m_card;
    QScrollArea *m_scroll;
    QWidget *m_results;
    QVBoxLayout *m_resultsLayout;
    QLabel *m_empty;
    QString m_kind;
    QList<SearchHit> m_hits;
    QList<QPushButton *> m_rows;
    int m_current = -1;
};
