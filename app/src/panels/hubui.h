#pragma once

// Building blocks the Model Hub's model and dataset pages share: labels, pills, surfaces,
// publisher rows, specification rows, tables and compact numbers.

#include "widgets/surface.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonValue>
#include <QLabel>
#include <QLocale>
#include <QResizeEvent>
#include <QTableWidget>
#include <QVBoxLayout>
#include <cmath>

namespace HubUi {

inline QLabel *label(const QString &text, const QString &style, QWidget *parent) {
    auto *widget = new QLabel(text, parent);
    widget->setTextFormat(Qt::PlainText);
    widget->setObjectName(style);
    widget->setWordWrap(true);
    widget->setMinimumWidth(0);
    widget->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return widget;
}

inline QString known(const QString &value) {
    return value.isEmpty() ? QStringLiteral("Not reported") : value;
}

inline QString number(double value) {
    if (value <= 0 || !std::isfinite(value)) return QStringLiteral("Not reported");
    if (value >= 1e9) return QString::number(value / 1e9, 'f', 1) + "B";
    if (value >= 1e6) return QString::number(value / 1e6, 'f', 1) + "M";
    if (value >= 1e3) return QString::number(value / 1e3, 'f', 1) + "K";
    return QString::number(value, 'f', 0);
}

// Row counts as the Hub writes them: "2.1M", "980k", "3.4k", "870".
inline QString countLabel(double count) {
    if (count == 0) return QStringLiteral("0");
    if (count > 0 && count < 1e6 && count >= 1e3) {
        const double k = count / 1e3;
        QString text = QString::number(k, 'f', k < 10 ? 1 : 0);
        if (text.endsWith(QStringLiteral(".0"))) text.chop(2);
        return text + QStringLiteral("k");
    }
    return number(count);
}

inline QString strings(const QJsonValue &value) {
    QStringList result;
    for (const auto &entry : value.toArray()) result << entry.toString();
    return result.isEmpty() ? QStringLiteral("Not reported") : result.join(", ");
}

inline QVBoxLayout *surface(QWidget *parent, const QString &title = {}) {
    auto *body = Surface::card(parent);
    body->parentWidget()->setObjectName("hubSurface");
    body->setContentsMargins(22, 21, 22, 21);
    body->setSpacing(14);
    if (!title.isEmpty()) body->addWidget(label(title, "hubSectionTitle", body->parentWidget()));
    return body;
}

inline QLabel *avatar(const QString &publisher, QWidget *parent) {
    auto *mark = label(publisher.left(1).toUpper(), "hubPublisherAvatar", parent);
    mark->setFixedSize(25, 25);
    mark->setAlignment(Qt::AlignCenter);
    mark->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return mark;
}

inline QWidget *publisherRow(const QString &publisher, QWidget *parent) {
    auto *widget = new QWidget(parent);
    auto *layout = new QHBoxLayout(widget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    layout->addWidget(avatar(publisher, widget));
    layout->addWidget(label(publisher, "hubPublisher", widget), 1);
    return widget;
}

// Tags stay on one line; full metadata remains available on hover and in details.
class HubPill : public QLabel {
public:
    HubPill(const QString &text, QWidget *parent) : QLabel(text, parent), m_text(text) {
        setTextFormat(Qt::PlainText);
        setWordWrap(false);
        setIndent(0);
        setToolTip(text);
        setAccessibleName(text);
        setMinimumWidth(0);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }
    QSize sizeHint() const override {
        ensurePolished();
        // Size from the stylesheet's real padding and border, so a bordered status pill never elides.
        const QMargins m = contentsMargins();
        return {fontMetrics().horizontalAdvance(m_text) + qMax(16, m.left() + m.right()) + 2,
                fontMetrics().height() + qMax(6, m.top() + m.bottom())};
    }
    QSize minimumSizeHint() const override { return {0, sizeHint().height()}; }
protected:
    void resizeEvent(QResizeEvent *event) override {
        QLabel::resizeEvent(event);
        setText(fontMetrics().elidedText(m_text, Qt::ElideRight, qMax(0, contentsRect().width())));
    }
private:
    QString m_text;
};

inline QLabel *pill(const QString &text, QWidget *parent, const QString &style = "hubPill") {
    auto *widget = new HubPill(text, parent);
    widget->setObjectName(style);
    return widget;
}

inline void addPills(QVBoxLayout *body, const QStringList &values) {
    auto *row = new QHBoxLayout;
    row->setSpacing(6);
    for (const auto &value : values) {
        if (!value.isEmpty() && value != "Not reported") row->addWidget(pill(value, body->parentWidget()));
    }
    row->addStretch();
    body->addLayout(row);
}

inline void addSpec(QVBoxLayout *layout, const QString &name, const QString &value) {
    auto *frame = new QFrame(layout->parentWidget());
    frame->setObjectName("hubSpecRow");
    auto *row = new QHBoxLayout(frame);
    row->setContentsMargins(0, 10, 0, 10);
    row->setSpacing(18);
    row->addWidget(label(name, "hubMeta", frame), 1);
    auto *text = label(value, "hubValue", frame);
    text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    text->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    row->addWidget(text, 2);
    layout->addWidget(frame);
}

inline QTableWidget *table(const QStringList &headers, QWidget *parent) {
    auto *widget = new QTableWidget(0, headers.size(), parent);
    widget->setHorizontalHeaderLabels(headers);
    widget->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    widget->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    widget->verticalHeader()->hide();
    widget->setEditTriggers(QAbstractItemView::NoEditTriggers);
    widget->setSelectionBehavior(QAbstractItemView::SelectRows);
    widget->setWordWrap(true);
    widget->setShowGrid(false);
    widget->setMinimumHeight(220);
    return widget;
}

}  // namespace HubUi
