#include "widgets/plaintextlabels.h"

#include <QApplication>
#include <QEvent>
#include <QLabel>

void PlainTextLabels::install() {
    static PlainTextLabels *filter = nullptr;
    if (filter || !qApp) return;
    filter = new PlainTextLabels(qApp);
    qApp->installEventFilter(filter);
}

bool PlainTextLabels::eventFilter(QObject *watched, QEvent *event) {
    // Polish comes before a label is first measured or painted. Qt's tooltip is a label too, and is
    // polished before it is given its text.
    if (event->type() == QEvent::Polish)
        if (auto *label = qobject_cast<QLabel *>(watched); label && label->textFormat() == Qt::AutoText)
            label->setTextFormat(Qt::PlainText);
    return false;
}
