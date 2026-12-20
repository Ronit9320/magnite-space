#include "widgets/uikit.h"

#include "theme.h"

#include <QFont>
#include <QFrame>
#include <QBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QStyle>

namespace UiKit {
namespace {
void repolish(QWidget *widget) {
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}
}  // namespace

QLabel *eyebrow(const QString &text, QWidget *parent) {
    auto *label = new QLabel(parent);
    label->setText(text);
    makeEyebrow(label);
    return label;
}

void makeEyebrow(QLabel *label) {
    const QString words = label->accessibleName().isEmpty() ? label->text() : label->accessibleName();
    label->setAccessibleName(words);
    label->setTextFormat(Qt::PlainText);
    label->setText(words.toUpper());
    label->setProperty("eyebrow", true);
    repolish(label);
}

void eyebrowHeader(QHeaderView *header) {
    // Section text comes from the model, so the capitals come from the font rather than the text.
    QFont font = header->font();
    font.setCapitalization(QFont::AllUppercase);
    font.setPixelSize(Theme::eyebrowFontPx());
    font.setWeight(QFont::Medium);
    font.setLetterSpacing(QFont::AbsoluteSpacing, Theme::eyebrowTrackingPx());
    header->setFont(font);
    header->setProperty("eyebrow", true);
    repolish(header);
}

QFrame *hairline(Qt::Orientation orientation, QWidget *parent) {
    auto *line = new QFrame(parent);
    line->setObjectName("hairline");
    line->setFrameShape(QFrame::NoFrame);
    line->setProperty("orientation", orientation == Qt::Horizontal ? "horizontal" : "vertical");
    if (orientation == Qt::Horizontal) {
        line->setFixedHeight(1);
        line->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    } else {
        line->setFixedWidth(1);
        line->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    }
    return line;
}

void setRowDivider(QWidget *row, bool on) {
    row->setAttribute(Qt::WA_StyledBackground, true);   // a plain QWidget only paints its style sheet with this
    row->setProperty("rowDivider", on);
    repolish(row);
}

QLabel *badge(const QString &text, const QString &tone, QWidget *parent) {
    auto *label = new QLabel(parent);
    label->setObjectName("statusBadge");
    label->setAlignment(Qt::AlignCenter);
    label->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    setBadge(label, text, tone);
    return label;
}

void setBadge(QLabel *badge, const QString &text, const QString &tone) {
    badge->setText(text);
    badge->setAccessibleName(text);
    if (badge->property("tone").toString() != tone) {
        badge->setProperty("tone", tone);
        repolish(badge);
    }
}

QLabel *tag(const QString &text, const QString &tone, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setObjectName("statusTag");
    label->setProperty("tone", tone);
    label->setAlignment(Qt::AlignCenter);
    label->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    return label;
}

QLabel *keycap(const QString &text, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setObjectName("keycap");
    label->setAlignment(Qt::AlignCenter);
    label->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    return label;
}

DialogBands dialogBands(QWidget *dialog, int pad) {
    auto *root = new QVBoxLayout(dialog);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto *headerWidget = new QWidget(dialog);
    headerWidget->setObjectName("dialogHeader");
    headerWidget->setProperty("windowDragRegion", true);
    auto *header = new QHBoxLayout(headerWidget);
    header->setContentsMargins(pad, 16, pad - 8, 14);
    header->setSpacing(8);
    root->addWidget(headerWidget);
    root->addWidget(hairline(Qt::Horizontal, dialog));
    auto *body = new QVBoxLayout;
    body->setContentsMargins(pad, 16, pad, 16);
    body->setSpacing(10);
    root->addLayout(body, 1);
    root->addWidget(hairline(Qt::Horizontal, dialog));
    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(pad, 14, pad, 16);
    footer->setSpacing(8);
    root->addLayout(footer);
    return {headerWidget, header, body, footer};
}

}  // namespace UiKit
