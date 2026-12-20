#pragma once

#include "theme.h"

#include <QFrame>
#include <QLabel>
#include <QWidget>

namespace DialogChrome {
// G5: a dialog has a small title, an edge-to-edge divider under its header and another above its footer
// (the row that holds footerButton). Returns what is wrong, or an empty string.
inline QString problem(QWidget *dialog, QLabel *title, QWidget *footerButton) {
    if (!dialog || !title || !footerButton) return QStringLiteral("dialog, title or footer button missing");
    QStringList wrong;
    if (title->font().pixelSize() != Theme::dialogTitlePx())
        wrong << QString("title is %1px, not %2px").arg(title->font().pixelSize()).arg(Theme::dialogTitlePx());
    const int titleBottom = title->mapTo(dialog, QPoint(0, title->height())).y();
    const int footerTop = footerButton->mapTo(dialog, QPoint(0, 0)).y();
    bool under = false, above = false;
    for (auto *line : dialog->findChildren<QFrame *>("hairline")) {
        if (!line->isVisibleTo(dialog) || line->height() != 1) continue;
        const QPoint at = line->mapTo(dialog, QPoint(0, 0));
        const bool fullWidth = at.x() <= 1 && at.x() + line->width() >= dialog->width() - 1;
        if (!fullWidth) continue;
        under |= at.y() >= titleBottom && at.y() <= titleBottom + 24;
        above |= at.y() < footerTop && at.y() >= footerTop - 80;   // a narrow footer stacks two rows
    }
    if (!under) wrong << "no edge-to-edge divider under the header";
    if (!above) wrong << "no edge-to-edge divider above the footer";
    if (!under || !above) {
        QStringList lines;
        for (auto *line : dialog->findChildren<QFrame *>("hairline"))
            if (line->isVisibleTo(dialog)) { const QPoint at = line->mapTo(dialog, QPoint(0, 0)); lines << QString("%1,%2 %3x%4").arg(at.x()).arg(at.y()).arg(line->width()).arg(line->height()); }
        wrong << QString("dialog %1x%2, title bottom %3, footer top %4, lines %5").arg(dialog->width()).arg(dialog->height()).arg(titleBottom).arg(footerTop).arg(lines.join(" / "));
    }
    return wrong.join("; ");
}
}  // namespace DialogChrome
