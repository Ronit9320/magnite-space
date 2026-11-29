#include "panels/blueprintconnections.h"

#include "panels/blueprintpreview.h"
#include "theme.h"
#include "widgets/button.h"
#include "widgets/combobox.h"
#include "widgets/settingswindow.h"

#include <algorithm>
#include <cmath>

#include <QFrame>
#include <QGraphicsObject>
#include <QGraphicsPathItem>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QHash>
#include <QJsonArray>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPathStroker>
#include <QPointer>
#include <QScreen>
#include <QSignalBlocker>
#include <QStyleOptionGraphicsItem>
#include <QVBoxLayout>

namespace {
// Columns leave room between cards for each line's label.
constexpr qreal CardWidth = 230, CardHeight = 76, ColumnGap = CardWidth + 250, RowGap = 100;

QLabel *text(const QString &value, const char *style = "cardMeta") {
    auto *label = new QLabel(value);
    label->setTextFormat(Qt::PlainText);
    label->setObjectName(style);
    label->setWordWrap(true);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}

QString elided(const QString &value, const QFont &font, qreal width) {
    return QFontMetricsF(font).elidedText(value, Qt::ElideRight, width);
}

class Card : public QGraphicsObject {
public:
    explicit Card(const QJsonObject &blueprint) : m_blueprint(blueprint) {
        setFlag(ItemIsSelectable);
        setData(0, "card:" + blueprint["id"].toString());
        setToolTip(blueprint["name"].toString());
        setCursor(Qt::PointingHandCursor);
    }
    QRectF boundingRect() const override { return {0, 0, CardWidth, CardHeight}; }
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *) override {
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(QPen(QColor(isSelected() ? Theme::accentPrimary() : Theme::surfaceBorder()), isSelected() ? 2 : 1));
        painter->setBrush(QColor(Theme::surfaceFill()));
        painter->drawRoundedRect(boundingRect().adjusted(1, 1, -1, -1), 10, 10);
        auto title = painter->font();
        title.setBold(true);
        painter->setFont(title);
        painter->setPen(QColor(Theme::textPrimary()));
        painter->drawText(QRectF(14, 10, CardWidth - 28, 20), Qt::AlignLeft | Qt::AlignVCenter,
                          elided(m_blueprint["name"].toString(), title, CardWidth - 28));
        auto meta = title;
        meta.setBold(false);
        painter->setFont(meta);
        painter->setPen(QColor(Theme::textMuted()));
        QStringList parts{QString("Rev %1").arg(m_blueprint["revision"].toInt())};
        if (const int calls = m_blueprint["calls"].toInt()) parts << QString("calls %1").arg(calls);
        if (const int used = m_blueprint["called_by"].toInt()) parts << QString("used by %1").arg(used);
        painter->drawText(QRectF(14, 32, CardWidth - 28, 18), Qt::AlignLeft | Qt::AlignVCenter, parts.join(" · "));
        const auto trigger = m_blueprint["trigger"].toString();
        if (m_blueprint["unreadable"].toBool()) {
            painter->setPen(QColor(Theme::statusError()));
            painter->drawText(QRectF(14, 51, CardWidth - 28, 18), Qt::AlignLeft | Qt::AlignVCenter,
                              "This revision cannot be read");
        } else if (!trigger.isEmpty()) {
            painter->setPen(QColor(Theme::accentLabel()));
            painter->drawText(QRectF(14, 51, CardWidth - 28, 18), Qt::AlignLeft | Qt::AlignVCenter,
                              trigger == "folder" ? "Runs when files arrive" : "Runs on a schedule");
        }
    }
    QJsonObject blueprint() const { return m_blueprint; }

private:
    QJsonObject m_blueprint;
};

class Link : public QGraphicsPathItem {
public:
    Link(const QJsonObject &link, const QPointF &from, const QPointF &to, int lane) : m_link(link) {
        setFlag(ItemIsSelectable);
        setData(0, "link:" + link["parent_id"].toString() + ":" + link["node_id"].toString());
        setCursor(Qt::PointingHandCursor);
        QPainterPath path(from);
        const qreal bend = qMax<qreal>(60, (to.x() - from.x()) / 2);
        path.cubicTo(from + QPointF(bend, lane * 10), to - QPointF(bend, -lane * 10), to);
        setPath(path);
        setZValue(-1);
        const auto status = link["status"].toString();
        auto label = QString("%1 · Rev %2").arg(link["node_name"].toString()).arg(link["pinned"].toInt());
        if (status == "outdated") label += QString(" (Rev %1 available)").arg(link["latest"].toInt());
        if (status == "missing") label += " (deleted)";
        if (status == "missing_revision") label += " (revision missing)";
        if (link["operation"] == "for-each") label = "For each: " + label;
        // The label sits on a small plate in the gap between the columns, so lines never cross its text.
        m_plate = new QGraphicsRectItem(this);
        m_plate->setPen(Qt::NoPen);
        m_plate->setBrush(QColor(Theme::canvasBackground()));
        m_label = new QGraphicsSimpleTextItem(label, this);
        auto small = m_label->font();
        if (small.pointSizeF() > 0) small.setPointSizeF(small.pointSizeF() * 0.9);
        m_label->setFont(small);
        m_label->setBrush(QColor(colour()));
        QFontMetricsF metrics(small);
        m_label->setText(metrics.elidedText(label, Qt::ElideRight, ColumnGap - CardWidth - 24));
        const auto middle = path.pointAtPercent(0.5);
        const auto size = m_label->boundingRect().size();
        m_label->setPos(middle.x() - size.width() / 2, middle.y() - size.height() / 2 + lane * 18);
        m_plate->setRect(m_label->pos().x() - 4, m_label->pos().y() - 1, size.width() + 8, size.height() + 2);
        m_label->setToolTip(label);
    }
    QString colour() const {
        const auto status = m_link["status"].toString();
        return status.startsWith("missing") ? Theme::statusError() : status == "outdated" ? Theme::statusWarning()
                                                                              : Theme::blueprintFamilyWorkflows();
    }
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *) override {
        painter->setRenderHint(QPainter::Antialiasing);
        QPen pen(QColor(colour()), isSelected() ? 3 : 1.6);
        if (m_link["status"] != "current") pen.setStyle(Qt::DashLine);
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(path());
        // An arrowhead at the child end.
        const auto end = path().pointAtPercent(1), before = path().pointAtPercent(0.97);
        const auto angle = std::atan2(end.y() - before.y(), end.x() - before.x());
        QPolygonF head{end, end - QPointF(9 * std::cos(angle - 0.45), 9 * std::sin(angle - 0.45)),
                       end - QPointF(9 * std::cos(angle + 0.45), 9 * std::sin(angle + 0.45))};
        painter->setBrush(QColor(colour()));
        painter->drawPolygon(head);
    }
    QPainterPath shape() const override {
        QPainterPathStroker stroker;
        stroker.setWidth(14);
        auto area = stroker.createStroke(path());
        area.addPolygon(mapFromItem(m_label, m_label->boundingRect()));
        return area;
    }
    QJsonObject link() const { return m_link; }

private:
    QJsonObject m_link;
    QGraphicsRectItem *m_plate;
    QGraphicsSimpleTextItem *m_label;
};

class ConnectionsDialog : public SettingsDetailDialog {
public:
    ConnectionsDialog(BlueprintPreview &preview, QWidget *parent) : SettingsDetailDialog(parent), m_preview(preview) {
        setObjectName("blueprintConnectionsDialog");
        setWindowTitle("Connections");
        auto *body = new QVBoxLayout(this);
        body->setSpacing(7);
        body->addWidget(text(windowTitle(), "headingLabel"));
        body->addWidget(text("Each card is a saved blueprint; each line is a Run blueprint or For each step and the "
                             "revision it pins. Dashed lines point at an older revision or a deleted blueprint."));
        m_scene = new QGraphicsScene(this);
        m_view = new QGraphicsView(m_scene);
        m_view->setObjectName("blueprintConnections");
        m_view->setAccessibleName("Blueprint connections");
        m_view->setRenderHint(QPainter::Antialiasing);
        m_view->setBackgroundBrush(QColor(Theme::canvasBackground()));
        m_view->setFrameShape(QFrame::NoFrame);
        m_view->setDragMode(QGraphicsView::ScrollHandDrag);
        body->addWidget(m_view, 1);
        m_detail = text("Loading…");
        body->addWidget(m_detail);
        m_error = text({}, "blueprintError");
        m_error->hide();
        body->addWidget(m_error);
        auto *actions = new QHBoxLayout;
        m_open = new Button("Open");
        m_open->setObjectName("connectionsOpen");
        // Wide enough for "Open the caller", which it says when a line is selected.
        m_open->setMinimumWidth(QFontMetrics(m_open->font()).horizontalAdvance("Open the caller") + 40);
        m_latest = new Button("Use the latest revision");
        m_latest->setObjectName("connectionsLatest");
        m_choice = new ComboBox;
        m_choice->setObjectName("connectionsChoice");
        m_choice->setAccessibleName("Replace with");
        m_choice->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_choice->setMinimumContentsLength(18);
        m_replace = new Button("Replace");
        m_replace->setObjectName("connectionsReplace");
        auto *close = new Button("Close");
        actions->addWidget(m_open);
        actions->addWidget(m_latest);
        actions->addSpacing(12);
        actions->addWidget(m_choice);
        actions->addWidget(m_replace);
        actions->addStretch();
        actions->addWidget(close);
        body->addLayout(actions);
        connect(close, &Button::clicked, this, &QDialog::reject);
        connect(m_open, &Button::clicked, this, [this] {
            if (m_openId.isEmpty()) return;
            accept();
        });
        connect(m_latest, &Button::clicked, this, [this] {
            const auto link = selectedLink();
            pin(link, link["child_id"].toString(), link["latest"].toInteger());
        });
        connect(m_replace, &Button::clicked, this, [this] {
            const auto choice = m_blueprints.value(m_choice->currentData().toString());
            pin(selectedLink(), choice["id"].toString(), choice["revision"].toInteger());
        });
        connect(m_scene, &QGraphicsScene::selectionChanged, this, [this] { describe(); });
        describe();
        load();
        const int available = parent && parent->screen() ? parent->screen()->availableGeometry().height() : 900;
        resize(1000, qMin(700, int(available * .9)));
    }

    // The scene is a child, destroyed after this dialog's members: stop its selectionChanged from reaching
    // describe() while it deletes its items.
    ~ConnectionsDialog() override { m_scene->disconnect(this); }

    QString openId() const { return m_openId; }
    bool changed() const { return m_changed; }

    void mouseDoubleClick(const QString &id) {
        m_openId = id;
        accept();
    }

private:
    void load() {
        QPointer self(this);
        m_preview.api("GET", "/blueprints/connections", {}, [self](const QJsonObject &doc, const QString &error) {
            if (!self) return;
            if (!error.isEmpty()) {
                self->m_detail->setText(error);
                return;
            }
            self->build(doc);
        });
    }

    void build(const QJsonObject &doc) {
        const auto selected = m_scene->selectedItems().isEmpty() ? QString()
            : m_scene->selectedItems().first()->data(0).toString();
        {
            // No selectionChanged while items are destroyed: describe() would read a half-deleted line.
            const QSignalBlocker quiet(m_scene);
            m_scene->clearSelection();
            m_scene->clear();
        }
        m_blueprints.clear();
        m_order.clear();
        for (const auto &value : doc["blueprints"].toArray()) {  // Sorted by name.
            m_blueprints.insert(value.toObject()["id"].toString(), value.toObject());
            m_order << value.toObject()["id"].toString();
        }
        const auto links = doc["links"].toArray();
        // Depth: callers on the left, the blueprints they run to their right. A cycle saved by hand only
        // draws a line backwards: passes and depth are both bounded.
        QHash<QString, int> depth;
        for (const auto &id : m_blueprints.keys()) depth[id] = 0;
        for (int pass = 0; pass <= m_blueprints.size(); ++pass) {
            bool changed = false;
            for (const auto &value : links) {
                const auto link = value.toObject();
                const auto from = link["parent_id"].toString(), to = link["child_id"].toString();
                if (depth.contains(from) && depth.contains(to) && depth[to] < depth[from] + 1 && depth[from] < 32) {
                    depth[to] = depth[from] + 1;
                    changed = true;
                }
            }
            if (!changed) break;
        }
        // Column by column, each blueprint goes near the average row of its callers, so lines run level.
        int columns = 0;
        for (const auto value : depth) columns = qMax(columns, value + 1);
        QHash<QString, qreal> row;
        QHash<QString, Card *> cards;
        for (int column = 0; column < columns; ++column) {
            QList<QJsonObject> members;
            for (const auto &value : doc["blueprints"].toArray())  // Sorted by name.
                if (depth.value(value.toObject()["id"].toString()) == column) members << value.toObject();
            QHash<QString, qreal> wanted;
            for (int i = 0; i < members.size(); ++i) {
                const auto id = members[i]["id"].toString();
                qreal sum = 0;
                int count = 0;
                for (const auto &value : links) {
                    const auto link = value.toObject();
                    if (link["child_id"] == id && row.contains(link["parent_id"].toString())) {
                        sum += row[link["parent_id"].toString()];
                        ++count;
                    }
                }
                wanted[id] = count ? sum / count : 1e6 + i;  // Blueprints nobody calls keep name order, last.
            }
            std::stable_sort(members.begin(), members.end(), [&](const QJsonObject &a, const QJsonObject &b) {
                return wanted[a["id"].toString()] < wanted[b["id"].toString()];
            });
            qreal next = 0;
            for (const auto &blueprint : members) {
                const auto id = blueprint["id"].toString();
                const qreal place = qMax(next, wanted[id] < 1e6 ? wanted[id] : next);
                row[id] = place;
                next = place + 1;
                auto *card = new Card(blueprint);
                card->setPos(column * ColumnGap, place * RowGap);
                m_scene->addItem(card);
                cards.insert(id, card);
            }
        }
        QHash<QString, int> lanes;
        for (const auto &value : links) {
            const auto link = value.toObject();
            auto *from = cards.value(link["parent_id"].toString());
            if (!from) continue;
            auto *to = cards.value(link["child_id"].toString());
            const QPointF start = from->pos() + QPointF(CardWidth, CardHeight / 2);
            // A deleted child has no card: the line ends in empty space beside its caller.
            const QPointF end = to ? to->pos() + QPointF(0, CardHeight / 2) : start + QPointF(ColumnGap - CardWidth, 0);
            const auto pair = link["parent_id"].toString() + ">" + link["child_id"].toString();
            m_scene->addItem(new Link(link, start, end, lanes[pair]++));
        }
        m_scene->setSceneRect(m_scene->itemsBoundingRect().adjusted(-40, -40, 40, 40));
        if (!m_fitted) {
            // Zoom out enough to show the whole map, but never below 60% so card text stays readable.
            m_fitted = true;
            const auto area = m_view->viewport()->size();
            const auto rect = m_scene->sceneRect();
            const qreal scale = qBound<qreal>(0.6, qMin(area.width() / rect.width(), area.height() / rect.height()), 1.0);
            m_view->resetTransform();
            m_view->scale(scale, scale);
            m_view->centerOn(rect.left() + area.width() / (2 * scale), rect.top() + area.height() / (2 * scale));
        }
        for (auto *item : m_scene->items())
            if (!selected.isEmpty() && item->data(0).toString() == selected) item->setSelected(true);
        describe();
        if (!m_pendingError.isEmpty()) {
            m_error->setText(std::exchange(m_pendingError, {}));
            m_error->show();
        }
    }

    QJsonObject selectedLink() const {
        for (auto *item : m_scene->selectedItems())
            if (auto *link = dynamic_cast<Link *>(item)) return link->link();
        return {};
    }

    void describe() {
        m_error->hide();
        const auto link = selectedLink();
        Card *card = nullptr;
        for (auto *item : m_scene->selectedItems()) card = card ? card : dynamic_cast<Card *>(item);
        m_choice->clear();
        if (!link.isEmpty()) {
            const auto parent = m_blueprints.value(link["parent_id"].toString());
            const auto child = m_blueprints.value(link["child_id"].toString());
            const auto status = link["status"].toString();
            QString detail = QString("%1 runs %2 in its step %3, pinned to revision %4.")
                .arg(parent["name"].toString(), child.isEmpty() ? QString("a deleted blueprint") : child["name"].toString(),
                     link["node_name"].toString()).arg(link["pinned"].toInt());
            if (status == "outdated") detail += QString(" Revision %1 is the latest.").arg(link["latest"].toInt());
            if (status == "missing_revision") detail += QString(" That revision no longer exists; revision %1 does.")
                                                            .arg(link["latest"].toInt());
            // Re-pinning saves a new revision of the caller; unsaved edits to it would then conflict.
            const bool draft = m_preview.blueprint(link["parent_id"].toString())["dirty"].toBool();
            if (draft) detail += " Publish or discard your unsaved changes to the caller before changing this line.";
            m_detail->setText(detail);
            m_openId = link["parent_id"].toString();
            m_open->setText("Open the caller");
            m_open->setToolTip(parent["name"].toString());
            m_latest->setEnabled(!draft && (status == "outdated" || status == "missing_revision"));
            for (const auto &id : m_order) {
                const auto item = m_blueprints.value(id);
                if (id != link["parent_id"].toString() && id != link["child_id"].toString() && !item["unreadable"].toBool())
                    m_choice->addItem(QString("%1 · Rev %2").arg(item["name"].toString()).arg(item["revision"].toInt()), id);
            }
            m_choice->setEnabled(!draft && m_choice->count() > 0);
            m_replace->setEnabled(!draft && m_choice->count() > 0);
        } else {
            m_openId = card ? card->blueprint()["id"].toString() : QString();
            m_detail->setText(card ? QString("%1, revision %2. Double-click a card to open it.")
                                         .arg(card->blueprint()["name"].toString()).arg(card->blueprint()["revision"].toInt())
                                   : m_blueprints.isEmpty() ? QString("No saved blueprints yet.")
                                   : QString("Select a card to open it, or a line to change which blueprint it runs."));
            m_open->setText("Open");
            m_open->setToolTip({});
            m_latest->setEnabled(false);
            m_choice->setEnabled(false);
            m_replace->setEnabled(false);
        }
        m_open->setEnabled(!m_openId.isEmpty());
    }

    void pin(const QJsonObject &link, const QString &child, qint64 revision) {
        if (link.isEmpty() || child.isEmpty() || revision < 1) return;
        const auto parent = link["parent_id"].toString();
        const auto path = QString("/blueprints/%1/nodes/%2/child?expected_revision=%3")
            .arg(parent, link["node_id"].toString()).arg(link["parent_revision"].toInteger());
        m_latest->setEnabled(false);
        m_replace->setEnabled(false);
        QPointer self(this);
        m_preview.api("PUT", path, QJsonObject{{"blueprint_id", child}, {"revision", revision}},
            [self](const QJsonObject &, const QString &error) {
            if (!self) return;
            // Reload either way: after a conflict the map (and the caller's revision) has moved on.
            if (!error.isEmpty()) self->m_pendingError = error;
            else self->m_changed = true;
            self->load();
        });
    }

    BlueprintPreview &m_preview;
    QGraphicsScene *m_scene;
    QGraphicsView *m_view;
    QLabel *m_detail, *m_error;
    Button *m_open, *m_latest, *m_replace;
    ComboBox *m_choice;
    QHash<QString, QJsonObject> m_blueprints;
    QString m_openId, m_pendingError;
    QStringList m_order;
    bool m_fitted = false;
    bool m_changed = false;
};

class DoubleClick : public QObject {
public:
    DoubleClick(QGraphicsView *view, ConnectionsDialog *dialog) : QObject(view), m_view(view), m_dialog(dialog) {}
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() != QEvent::MouseButtonDblClick) return false;
        const auto *mouse = static_cast<QMouseEvent *>(event);
        for (auto *item = m_view->itemAt(mouse->position().toPoint()); item; item = item->parentItem())
            if (auto *card = dynamic_cast<Card *>(item)) {
                m_dialog->mouseDoubleClick(card->blueprint()["id"].toString());
                return true;
            }
        return false;
    }

private:
    QGraphicsView *m_view;
    ConnectionsDialog *m_dialog;
};
}  // namespace

QString openBlueprintConnections(BlueprintPreview &preview, QWidget *parent) {
    ConnectionsDialog dialog(preview, parent);
    auto *view = dialog.findChild<QGraphicsView *>("blueprintConnections");
    view->viewport()->installEventFilter(new DoubleClick(view, &dialog));
    const bool opened = dialog.exec() == QDialog::Accepted;
    // The library rebuilds when the saved list changes, so refresh only once the dialog is closed.
    if (dialog.changed()) preview.refreshSaved();
    return opened ? dialog.openId() : QString();
}
