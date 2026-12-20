#pragma once

#include <QString>
#include <Qt>

class QBoxLayout;
class QFrame;
class QHBoxLayout;
class QVBoxLayout;
class QHeaderView;
class QLabel;
class QWidget;

// The shared pieces every workspace uses instead of styling each case by hand. Their look lives in
// console.qss (dynamic properties and object names below) and their sizes and colours in theme.h.
namespace UiKit {

// G1: a small-caps heading for sections and table columns ("CONTINUE", "MODEL"): upper-case, letter-spaced,
// muted. The accessible name keeps the words as written, so a screen reader does not spell out capitals.
QLabel *eyebrow(const QString &text, QWidget *parent);
void makeEyebrow(QLabel *label);                      // the same, on a label that already exists
void eyebrowHeader(QHeaderView *header);              // a table header drawn the same way

// G2: a one-pixel divider line, horizontal (under a header, between rows) or vertical (between panes).
QFrame *hairline(Qt::Orientation orientation, QWidget *parent);
// A divider along the bottom edge of a list row.
void setRowDivider(QWidget *row, bool on = true);

// G6: a status value in an outlined badge ("Fits", "Training", "Completed").
// tone: ok (green), warn (amber), error (red), accent (orange), info (blue), muted (grey).
QLabel *badge(const QString &text, const QString &tone, QWidget *parent);
void setBadge(QLabel *badge, const QString &text, const QString &tone);
// A small tinted tag beside a name ("In library"): filled, no outline.
QLabel *tag(const QString &text, const QString &tone, QWidget *parent);

// A shortcut drawn as a key ("Ctrl K"): mono text on a filled cap.
QLabel *keycap(const QString &text, QWidget *parent);

// G5: a dialog in three bands: a header (small title, close), the body, a footer (actions), split by
// edge-to-edge dividers. Sets the dialog's layout; pad is the inset of each band's content.
struct DialogBands {
    QWidget *headerWidget;   // the header band (a window drag region)
    QHBoxLayout *header;     // title and close button go here
    QVBoxLayout *body;
    QHBoxLayout *footer;     // actions: left-aligned extras, a stretch, then Cancel and the primary action
};
DialogBands dialogBands(QWidget *dialog, int pad = 24);

}  // namespace UiKit
