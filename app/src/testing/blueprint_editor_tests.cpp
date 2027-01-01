#include "testing/dragevent.h"
#include "testing/blueprint_editor_tests.h"

#include "backend_client.h"
#include "panels/blueprintbindingfields.h"
#include "panels/blueprintdetails.h"
#include "panels/blueprintexplorer.h"
#include "panels/blueprintinspector.h"
#include "panels/hubdetailpage.h"
#include "panels/blueprintlauncher.h"
#include "panels/blueprintlibrarydock.h"
#include "panels/blueprintnewproject.h"
#include "panels/blueprintnodefields.h"
#include "panels/blueprintpanel.h"
#include "panels/blueprintquickadd.h"
#include "panels/blueprintpreview.h"
#include "panels/blueprinttopbar.h"
#include "panels/blueprintui.h"
#include "testing/blueprint_test_support.h"
#include "testing/dialogchrome.h"
#include "testing/textfit.h"
#include "theme.h"
#include "widgets/blueprintminimap.h"
#include "widgets/blueprintscene.h"
#include "widgets/blueprintstyle.h"
#include "widgets/blueprintview.h"
#include "widgets/floatingpanel.h"

#include <QContextMenuEvent>
#include <QDropEvent>
#include <QListWidget>
#include <QMimeData>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QCursor>
#include <QDir>
#include <QSet>
#include <QSettings>
#include <QFileSystemModel>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTreeView>
#include <QTreeWidget>
#include <QMenu>
#include <QRegularExpression>
#include <QTabWidget>
#include <QLineEdit>
#include <QCheckBox>
#include <QComboBox>
#include <QPlainTextEdit>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <optional>

#include <QColor>
#include <QImage>
#include <QJsonArray>
#include <QPainter>
#include <QtMath>
#include <cstdio>

using namespace BlueprintTest;

namespace {
int g_failures = 0;

void check(bool condition, const char *message) {
    g_failures += !condition;
    fprintf(stderr, "[blueprint-editor] %s %s\n", condition ? "ok:" : "FAIL:", message);
}

qreal luminance(const QColor &c) {
    auto linear = [](qreal v) { return v <= 0.04045 ? v / 12.92 : qPow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) + 0.0722 * linear(c.blueF());
}

qreal contrast(const QColor &a, const QColor &b) {
    const qreal x = luminance(a), y = luminance(b);
    return (qMax(x, y) + 0.05) / (qMin(x, y) + 0.05);
}

void checkStyle() {
    check(BlueprintStyle::typeFamily("integer") == "number" && BlueprintStyle::typeFamily("fields") == "object"
              && BlueprintStyle::typeFamily("adapter-ref") == "adapter" && BlueprintStyle::typeFamily("mystery") == "text",
          "port types map to the seven wire colours, unknown types as text");
    check(BlueprintStyle::typeFamily("index") == "number" && BlueprintStyle::typeFamily("order") == "object"
              && BlueprintStyle::typeFamily("array") == "array" && BlueprintStyle::typeFamily("receipt") == "receipt"
              && BlueprintStyle::typeFamily("boolean") == "boolean",
          "remaining port types map to their wire colours");
    check(BlueprintStyle::nodeFamily("dataset") == "sources" && BlueprintStyle::nodeFamily("reasoning") == "models"
              && BlueprintStyle::nodeFamily("tool") == "tools" && BlueprintStyle::nodeFamily("unheard-of") == "transform",
          "node kinds map to families, unknown kinds as Transform");
    check(BlueprintStyle::families() == QStringList({"sources", "transform", "flow", "knowledge", "workflows", "models", "tools", "output"})
              && BlueprintStyle::familyLabel("models") == "Models" && BlueprintStyle::familyLabel("sources") == "Sources",
          "families are ordered and labelled");
    check(BlueprintStyle::nodeIcon("dataset") == "database" && BlueprintStyle::nodeIcon("unheard-of") == "cpu",
          "node icons keep the canvas mapping");
    for (bool dark : {true, false}) {
        Theme::setDark(dark);
        bool wires = true, distinct = true;
        const QStringList types = {"text", "number", "boolean", "object", "array", "receipt", "adapter-ref"};
        for (const auto &type : types) wires &= contrast(BlueprintStyle::typeColor(type), QColor(Theme::canvasBackground())) >= 3.0;
        for (const auto &family : BlueprintStyle::families()) distinct &= BlueprintStyle::familyColor(family).isValid();
        check(wires, dark ? "dark wire colours reach 3:1 on the canvas" : "light wire colours reach 3:1 on the canvas");
        check(distinct, "every family has a valid colour");
    }
}

void checkScene(const BlueprintPreview &preview) {
    BlueprintScene scene(preview);
    auto a = preview.makeNode("input", "a", 0, 0), b = preview.makeNode("output", "b", 300, 0);
    scene.setGraph({{"nodes", QJsonArray{a, b}}, {"edges", QJsonArray{edge("a", "text", "b", "value")}}});
    check(scene.nodes().size() == 2 && scene.wires().size() == 1, "the scene builds one item per node and edge");
    auto *w = scene.wires().first();
    check(qAbs(w->path().boundingRect().height()) <= 1.0, "a wire between aligned pins stays straight");
    check(w->pen().color() == BlueprintStyle::typeColor("text"), "wires take the colour of their data type");
    check(scene.node("b")->pin(false, "value")->anchor().x() < scene.node("b")->sceneBoundingRect().center().x()
              && scene.node("a")->pin(true, "text")->anchor().x() > scene.node("a")->sceneBoundingRect().center().x(),
          "inputs sit on the left edge and outputs on the right");
    scene.setGraph({{"nodes", QJsonArray{b}}});
    check(!scene.node("b")->warning().isEmpty(), "an unconnected input shows a warning mark");
    check(scene.node("b")->warning().contains(preview.portLabel(b["in"].toArray().first().toObject()) + " is not connected"),
          "the warning names the unconnected port");
    {
        auto bare = b;
        bare.remove("x");
        bare.remove("y");
        const QJsonObject loose{{"nodes", QJsonArray{a, bare}},
                                {"edges", QJsonArray{edge("a", "text", "b", "value"), edge("a", "text", "ghost", "value")}}};
        scene.setGraph(loose);
        check(scene.graph() == loose, "the scene returns the graph exactly as given, with dangling edges and no x/y");
        check(scene.node("b")->warning().isEmpty(), "a fully connected node has no warning");
        auto bad = preview.makeNode("parse-json", "p", 0, 200);
        const auto name = bad["name"].toString();
        bad["name"] = name;
        QString issueLine;
        for (const auto &line : preview.issues({{"nodes", QJsonArray{a, bad}}}))
            if (line.startsWith(name + " ")) issueLine = line;
        scene.setGraph({{"nodes", QJsonArray{a, bad}}});
        check(!issueLine.isEmpty() && scene.node("p")->warning().contains(issueLine),
              "a validation issue for a node appears in its warning");
    }
    scene.setGraph(preview.example());
    if (!scene.wires().isEmpty()) scene.wires().first()->setActive(true);
    scene.nodes().first()->setRunStatus("running");
    QImage frame(900, 600, QImage::Format_ARGB32_Premultiplied);
    frame.fill(Qt::black);
    QPainter painter(&frame);
    scene.render(&painter);
    painter.end();
    bool painted = false;
    for (int y = 0; y < frame.height() && !painted; ++y)
        for (int x = 0; x < frame.width() && !painted; ++x) painted = frame.pixel(x, y) != QColor(Qt::black).rgba();
    check(painted, "the scene paints nodes, pins and wires");
    check(scene.nodes().size() == preview.example()["nodes"].toArray().size(),
          "the legacy order example renders every node");
    auto odd = preview.makeNode("output", "odd", 0, 0);
    odd["kind"] = "unheard-of";
    odd["operation"] = "unheard-of";
    auto in = odd["in"].toArray();
    auto p = in[0].toObject();
    p["type"] = "mystery";
    in[0] = p;
    odd["in"] = in;
    scene.setGraph({{"nodes", QJsonArray{odd}}});
    check(scene.node("odd") && scene.node("odd")->pin(false, "value"), "unknown kinds and port types still render");
    check(scene.node("odd")->family() == "transform"
              && scene.node("odd")->boundingRect().isValid(),
          "an unknown kind renders as a Transform node");
}

void wheel(QWidget *w, QPointF at, int delta) {
    QWheelEvent event(at, w->mapToGlobal(at.toPoint()), {}, QPoint(0, delta), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(w, &event);
}

void checkView(BlueprintPreview &preview) {
    BlueprintView view(preview);
    view.resize(900, 600);
    view.show();
    pump();
    const auto graph = preview.example();
    view.setGraph(graph);
    pump();
    check(view.graphScene()->graph() == graph && view.zoomPercent() > 0 && view.zoomPercent() <= 100,
          "the view fits a new graph on first show without rewriting it");
    view.fit();
    pump();
    const int fitted = view.zoomPercent();
    int emitted = 0;
    QObject::connect(&view, &BlueprintView::zoomChanged, [&](int) { ++emitted; });
    const QPointF centre(view.viewport()->width() / 2.0, view.viewport()->height() / 2.0);
    const QPointF cursor = centre + QPointF(150, 90);
    const QPointF underCursor = view.mapToScene(cursor.toPoint());
    wheel(view.viewport(), cursor, 120);
    check(view.zoomPercent() > fitted && emitted > 0, "wheel zooms the canvas");
    check((view.mapToScene(cursor.toPoint()) - underCursor).manhattanLength() < 2, "wheel zooms about the cursor");
    for (int i = 0; i < 40; ++i) wheel(view.viewport(), centre, 120);
    check(view.zoomPercent() == 250, "zoom stops at 2.5x");
    for (int i = 0; i < 80; ++i) wheel(view.viewport(), centre, -120);
    check(view.zoomPercent() == 25, "zoom out stops at 0.25x");
    view.fit();
    wheel(view.viewport(), centre, 120);
    // an empty point, found like the old fullscreen check
    const auto nodeBoxes = [&] {
        QList<QRectF> boxes;
        for (const auto &node : graph["nodes"].toArray())
            boxes << BlueprintScene::nodeRect(node.toObject()).adjusted(-16, -16, 16, 16);
        return boxes;
    }();
    std::optional<QPointF> empty;
    for (int y = 4; y < view.viewport()->height() && !empty; y += 12)
        for (int x = 4; x < view.viewport()->width(); x += 12) {
            const QPointF scene = view.mapToScene(QPoint(x, y));
            if (std::none_of(nodeBoxes.cbegin(), nodeBoxes.cend(), [&](const QRectF &r) { return r.contains(scene); })) {
                empty = QPointF(x, y);
                break;
            }
        }
    QHash<QString, int> moves;
    QObject::connect(&view, &BlueprintView::nodeMoved, [&](const QString &id, const QPoint &) { ++moves[id]; });
    const QPointF before = view.centerInGraph();
    check(empty.has_value(), "the example leaves empty canvas to drag");
    if (empty) drag(view.viewport(), *empty, *empty + QPointF(63, 29));
    check(view.centerInGraph() != before && moves.isEmpty(), "dragging the background pans without moving nodes");
    view.fit();
    pump();
    const QString first = graph["nodes"].toArray().first().toObject()["id"].toString();
    const auto centreOf = [&](const QString &id) {
        return viewPoint(view, view.graphScene()->node(id)->sceneBoundingRect().center());
    };
    QString picked;
    QObject::connect(&view, &BlueprintView::nodeSelected, [&](const QString &id) { picked = id; });
    const QPointF from = centreOf(first);
    const QPointF startPos = view.graphScene()->node(first)->pos();
    const QJsonObject savedGraph = view.graphScene()->graph();
    drag(view.viewport(), from, from + QPointF(40, 0), 30);
    check(moves.size() == 1 && moves.value(first) == 1, "dragging a node reports one move on release");
    check(view.graphScene()->node(first)->pos() != startPos && view.graphScene()->graph() == savedGraph,
          "the node moves in the scene while the stored graph stays untouched");
    check(picked == first && view.selection() == first, "pressing a node selects it");
    // a click without movement reports no move
    click(view.viewport(), centreOf(first));
    check(moves.value(first) == 1, "clicking a node without moving it reports no move");
    // setGraph keeps selection and camera, and does not refit after the user zoomed
    const QPointF cam = view.centerInGraph();
    const int zoomBefore = view.zoomPercent();
    view.setGraph(graph);
    check(view.selection() == first && view.zoomPercent() == zoomBefore && (view.centerInGraph() - cam).manhattanLength() < 1,
          "a rebuild keeps selection and camera once the user has moved the view");
    // setSelection is quiet; clearing by background click emits an empty id
    picked = "unset";
    view.setSelection(QString());
    check(view.selection().isEmpty() && picked == "unset", "setSelection changes the selection without a signal");
    view.setSelection(first);
    if (empty) click(view.viewport(), *empty);
    check(view.selection().isEmpty() && picked.isEmpty(), "clicking the background clears the selection");
    // keys
    view.setSelection("input");
    QString deleted, detailed;
    QObject::connect(&view, &BlueprintView::deleteRequested, [&](const QString &id) { deleted = id; });
    QObject::connect(&view, &BlueprintView::detailsRequested, [&](const QString &id) { detailed = id; });
    view.setSelection(first);
    key(view.viewport(), Qt::Key_Delete);
    check(deleted == first, "Delete asks to remove the selected node");
    deleted.clear();
    key(view.viewport(), Qt::Key_Backspace);
    check(deleted == first, "Backspace asks to remove the selected node");
    key(view.viewport(), Qt::Key_I, {}, "i");
    check(detailed == first, "I asks for the selected node's details");
    int adds = 0;
    QPointF addAt;
    QObject::connect(&view, &BlueprintView::quickAddRequested, [&](const QPoint &, const QPointF &g) { ++adds; addAt = g; });
    key(view.viewport(), Qt::Key_Space, {}, " ");
    key(&view, Qt::Key_Tab);  // the focused widget is the view; the dock's buttons make the viewport path a focus move
    check(adds == 2, "Space and Tab ask for quick add");
    if (empty) {
        QMouseEvent dbl(QEvent::MouseButtonDblClick, *empty, view.viewport()->mapToGlobal(empty->toPoint()),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(view.viewport(), &dbl);
        check(adds == 3 && (addAt - view.mapToScene(empty->toPoint())).manhattanLength() < 1,
              "double-clicking the background asks for quick add at that point");
    }
    const int z = view.zoomPercent();
    key(view.viewport(), Qt::Key_Plus, {}, "+");
    check(view.zoomPercent() > z, "+ zooms in");
    key(view.viewport(), Qt::Key_Minus, {}, "-");
    check(view.zoomPercent() == z || qAbs(view.zoomPercent() - z) <= 1, "- zooms out");
    const QPointF panFrom = view.centerInGraph();
    key(view.viewport(), Qt::Key_Left);
    check(view.centerInGraph().x() < panFrom.x(), "arrow keys pan");
    key(view.viewport(), Qt::Key_F);
    check(view.zoomPercent() == fitted, "F fits the graph");
    key(view.viewport(), Qt::Key_Right);
    key(view.viewport(), Qt::Key_Home);
    check(view.zoomPercent() == fitted, "Home fits the graph");
    // single selection: Ctrl-click never extends it
    {
        const auto ids = graph["nodes"].toArray();
        const QString a = ids.at(0).toObject()["id"].toString(), b = ids.at(1).toObject()["id"].toString();
        view.fit();
        pump();
        QStringList seenIds;
        const auto conn = QObject::connect(&view, &BlueprintView::nodeSelected, [&](const QString &id) { seenIds << id; });
        click(view.viewport(), centreOf(a), Qt::ControlModifier);
        click(view.viewport(), centreOf(b), Qt::ControlModifier);
        int selectedCount = 0;
        for (auto *node : view.graphScene()->nodes()) selectedCount += node->isSelected();
        check(selectedCount == 1 && view.selection() == b && view.graphScene()->node(b)->isSelected()
                  && !seenIds.isEmpty() && seenIds.last() == b,
              "Ctrl-clicking a second node selects only that node");
        QObject::disconnect(conn);
        deleted.clear();
        key(view.viewport(), Qt::Key_Delete);
        check(deleted == b, "Delete acts on the single selected node");
        key(view.viewport(), Qt::Key_Delete, Qt::ControlModifier);
        key(view.viewport(), Qt::Key_I, Qt::AltModifier, "i");
        key(view.viewport(), Qt::Key_Left, Qt::ControlModifier);
        check(deleted == b && detailed == first, "bare-key shortcuts ignore Ctrl and Alt combinations");
    }
    // focus keys leave the canvas instead of quick add
    {
        QWidget host;
        auto *layout = new QVBoxLayout(&host);
        auto *before = new QLineEdit, *after = new QLineEdit;
        BlueprintView inner(preview);
        layout->addWidget(before);
        layout->addWidget(&inner);
        layout->addWidget(after);
        host.resize(500, 600);
        host.show();
        pump();
        int innerAdds = 0;
        QObject::connect(&inner, &BlueprintView::quickAddRequested, [&](const QPoint &, const QPointF &) { ++innerAdds; });
        inner.setFocus();
        key(&inner, Qt::Key_Tab, Qt::ControlModifier);
        const bool inDock = host.focusWidget() && host.focusWidget() != &inner && inner.isAncestorOf(host.focusWidget());
        check(innerAdds == 0 && inDock, "Ctrl+Tab moves focus forward off the canvas into the dock");
        for (int i = 0; i < 12 && host.focusWidget() && host.focusWidget() != after; ++i) key(host.focusWidget(), Qt::Key_Tab);
        check(host.focusWidget() == after, "the dock leads on to the next widget");
        inner.setFocus();
        key(&inner, Qt::Key_Backtab, Qt::ShiftModifier);
        check(innerAdds == 0 && host.focusWidget() == before, "Shift+Tab moves focus back out of the canvas");
        check(inner.accessibleDescription().contains("Control+Tab") && inner.accessibleDescription().contains("Shift+Tab"),
              "the accessible description names the focus keys");
    }
    // menus
    QString menuNode;
    int canvasMenus = 0;
    QObject::connect(&view, &BlueprintView::nodeMenuRequested, [&](const QString &id, const QPoint &, const QPointF &) { menuNode = id; });
    QObject::connect(&view, &BlueprintView::canvasMenuRequested, [&](const QPoint &, const QPointF &) { ++canvasMenus; });
    const QPoint onNode = centreOf(first).toPoint();
    QContextMenuEvent menu(QContextMenuEvent::Mouse, onNode, view.viewport()->mapToGlobal(onNode));
    QCoreApplication::sendEvent(view.viewport(), &menu);
    check(menuNode == first && view.selection() == first, "right-clicking a node opens its menu and selects it");
    if (empty) {
        QContextMenuEvent bg(QContextMenuEvent::Mouse, empty->toPoint(), view.viewport()->mapToGlobal(empty->toPoint()));
        QCoreApplication::sendEvent(view.viewport(), &bg);
        check(canvasMenus == 1, "right-clicking the background opens the canvas menu");
    }
    // run states
    view.setRunStates({{first, "running"}}, first);
    check(view.graphScene()->node(first)->runStatus() == "running", "run states reach the nodes");
    view.setGraph(graph);
    check(view.graphScene()->node(first)->runStatus() == "running", "run states survive a rebuild");
    view.clearRunStates();
    check(view.graphScene()->node(first)->runStatus().isEmpty(), "clearing run states resets the nodes");
    check(view.accessibleName() == "Workflow graph" && view.accessibleDescription().contains("Delete"),
          "the canvas has an accessible name and description");
    // background dots
    view.fit();
    pump();
    const QImage shot = view.viewport()->grab().toImage();
    bool dots = false;
    for (int y = 0; y < 30 && !dots; ++y)
        for (int x = 0; x < 30 && !dots; ++x) dots = QColor(shot.pixel(x, y)) != QColor(Theme::canvasBackground());
    check(dots, "canvas dots stay visible");
    // performance
    QJsonArray nodes, edges;
    // Count nodes have a value pin on both sides, so every one of the 60 edges resolves to a wire.
    for (int i = 0; i < 40; ++i)
        nodes << preview.makeNode("count", QString("n%1").arg(i), (i % 8) * 260, (i / 8) * 160);
    for (int i = 0; i < 39; ++i) edges << edge(QString("n%1").arg(i), "value", QString("n%1").arg(i + 1), "value");
    for (int i = 0; i < 21; ++i) edges << edge(QString("n%1").arg(i), "value", QString("n%1").arg(i + 2), "value");
    view.setGraph({{"nodes", nodes}, {"edges", edges}});
    check(view.graphScene()->wires().size() == 60, "the performance graph draws all 60 wires");
    QElapsedTimer timer;
    timer.start();
    view.fit();
    for (int k = 0; k < 60; ++k) view.viewport()->repaint();
    check(timer.elapsed() < 1500, "a 40-node graph repaints 60 times in under 1.5 s");
}

QJsonObject findPort(const QJsonObject &graph, const QString &node, const QString &side, const QString &port) {
    for (const auto &n : graph["nodes"].toArray())
        if (n.toObject()["id"] == node)
            for (const auto &p : n.toObject()[side].toArray())
                if (p.toObject()["id"] == port) return p.toObject();
    return {};
}

void checkConnecting(BlueprintPreview &preview) {
    auto in = preview.makeNode("input", "in", 0, 0), cnt = preview.makeNode("count", "cnt", 0, 200),
         out = preview.makeNode("output", "out", 320, 0);
    QJsonObject g{{"nodes", QJsonArray{in, cnt, out}}, {"edges", QJsonArray{edge("in", "text", "out", "value")}}};
    check(preview.dropError(g, edge("in", "text", "cnt", "value")).contains("Text cannot connect to Array"),
          "dropping on an incompatible pin explains why with the existing text");
    check(preview.choosesType(out, "in", "value") && !preview.choosesType(cnt, "in", "value")
              && preview.choosesType(in, "out", "text"),
          "chooseType is read from the operation spec");
    int dropped = -1;
    auto r = preview.connectGraph(g, edge("cnt", "value", "out", "value"), &dropped);
    check(r["edges"].toArray().size() == 1 && r["edges"].toArray().first().toObject()["from"] == "cnt",
          "dropping on an occupied input replaces its wire");
    check(findPort(r, "out", "in", "value")["type"] == "integer" && dropped == 0,
          "a port that chooses its type adopts the wire's type");
    check(findPort(r, "out", "in", "value")["schema"].toObject()["type"] == "integer" && g["nodes"].toArray().size() == 3
              && findPort(g, "out", "in", "value")["type"] == "text",
          "the adopted port carries the contract schema and the input graph is untouched");
    // the target adopts the source type, and wires the retyped node can no longer hold are dropped
    auto parse = preview.makeNode("parse-json", "pj", 0, 400);
    QJsonObject h{{"nodes", QJsonArray{in, out, parse}},
                  {"edges", QJsonArray{edge("in", "text", "pj", "value"), edge("pj", "value", "out", "value")}}};
    dropped = -1;
    r = preview.connectGraph(h, edge("pj", "value", "out", "value"), &dropped);
    check(!r.isEmpty() && dropped == 0 && findPort(r, "out", "in", "value")["type"] == "object",
          "adopting a type keeps wires that stay valid");
    QJsonObject cycle{{"nodes", QJsonArray{in, cnt, out}}, {"edges", QJsonArray{}}};
    QString error;
    r = preview.connectGraph(cycle, edge("cnt", "value", "cnt", "value"), nullptr, &error);
    check(r.isEmpty() && !error.isEmpty(), "an invalid connection returns an empty graph and the reason");

    // free chooseType source adopts the target's type
    QJsonObject free{{"nodes", QJsonArray{in, cnt, out}}, {"edges", QJsonArray{}}};
    check(preview.dropError(free, edge("in", "text", "cnt", "value")).isEmpty(), "an unwired chooseType output may drop on a typed input");
    r = preview.connectGraph(free, edge("in", "text", "cnt", "value"));
    check(findPort(r, "in", "out", "text")["type"] == "array" && findPort(r, "in", "out", "text")["schema"].toObject()["type"] == "array",
          "a free output that chooses its type adopts the target's type");
    // retyping prunes other edges on the node that stop being valid
    auto cnt2 = preview.makeNode("count", "cnt2", 640, 0);
    QJsonObject stale{{"nodes", QJsonArray{in, cnt, out, cnt2}}, {"edges", QJsonArray{edge("out", "value", "cnt2", "value")}}};
    dropped = -1;
    r = preview.connectGraph(stale, edge("cnt", "value", "out", "value"), &dropped);
    check(dropped == 1 && r["edges"].toArray().size() == 1 && r["edges"].toArray().first().toObject()["from"] == "cnt",
          "retyping drops other edges on the node that become invalid and counts them");
    {
        const QPointF from(600, 0), to(0, 300);
        const QRectF bounds = WireItem::pathBetween(from, to).boundingRect();
        check(bounds.left() >= to.x() - 130 && bounds.right() <= from.x() + 130,
              "a backward wire stays within 130px beyond its endpoints");
        const auto forward = WireItem::pathBetween(QPointF(0, 0), QPointF(600, 300));
        const auto straight = WireItem::pathBetween(QPointF(0, 40), QPointF(300, 40));
        check(forward.elementAt(1).x == 300 && straight.elementCount() == 2,
              "forward wires keep their reach and aligned wires stay straight");
    }
    // (no fixture node can reach this from valid graphs: only a chooseType input retypes, and its sole edge is the replaced one)
    BlueprintView view(preview);
    view.resize(900, 600);
    view.show();
    view.setDropValidator([&](const QJsonObject &e) { return preview.dropError(g, e); });
    view.setGraph(g);
    pump();
    auto *viewport = view.viewport();
    const auto pinPoint = [&](const char *node, bool output, const char *port) {
        return viewPoint(view, view.graphScene()->node(node)->pin(output, port)->anchor());
    };
    QJsonObject asked;
    QObject::connect(&view, &BlueprintView::connectRequested, [&](const QJsonObject &e) { asked = e; });
    drag(viewport, pinPoint("cnt", true, "value"), pinPoint("out", false, "value"));
    check(asked == edge("cnt", "value", "out", "value"), "dragging from an output to an input asks to connect");
    asked = {};
    drag(viewport, pinPoint("in", true, "text"), pinPoint("cnt", false, "value"));
    check(asked.isEmpty() && visibleText(view, "cannot connect"),
          "an incompatible drop connects nothing and shows the reason");
    bool named = false;
    for (auto *label : view.findChildren<QLabel *>()) named |= label->isVisible() && label->objectName() == "blueprintDropMessage";
    check(named, "the reason is shown in the themed drop message label");
    QPointF emptyPoint = viewPoint(view, QPointF(160, 150));
    check(view.items(emptyPoint.toPoint()).isEmpty(), "the empty drop point is empty canvas");
    bool canvasDrop = false;
    QObject::connect(&view, &BlueprintView::wireDropped,
                     [&](const QString &from, const QString &, const QPoint &, const QPointF &) { canvasDrop = from == "cnt"; });
    drag(viewport, pinPoint("cnt", true, "value"), emptyPoint);
    check(canvasDrop, "dropping a wire on empty canvas is reported");
    // highlights while dragging
    {
        QMouseEvent press(QEvent::MouseButtonPress, pinPoint("in", true, "text"), viewport->mapToGlobal(pinPoint("in", true, "text").toPoint()),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(viewport, &press);
        const auto *countIn = view.graphScene()->node("cnt")->pin(false, "value");
        const auto *outIn = view.graphScene()->node("out")->pin(false, "value");
        check(countIn->highlight() == PinItem::Highlight::Dimmed && outIn->highlight() == PinItem::Highlight::Compatible,
              "pressing an output highlights compatible inputs and dims the others");
        QMouseEvent release(QEvent::MouseButtonRelease, emptyPoint, viewport->mapToGlobal(emptyPoint.toPoint()),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(viewport, &release);
        check(countIn->highlight() == PinItem::Highlight::None && outIn->highlight() == PinItem::Highlight::None,
              "releasing clears the pin highlights");
    }
    // picking up a wired input
    QJsonObject removedByDrag, reconnected;
    QObject::connect(&view, &BlueprintView::disconnectRequested, [&](const QJsonObject &e) { removedByDrag = e; });
    QObject::connect(&view, &BlueprintView::connectRequested, [&](const QJsonObject &e) { reconnected = e; });
    drag(viewport, pinPoint("out", false, "value"), emptyPoint);
    check(removedByDrag == edge("in", "text", "out", "value") && reconnected.isEmpty(),
          "dragging a wire off its input and dropping on empty canvas disconnects it");
    removedByDrag = {};
    drag(viewport, pinPoint("out", false, "value"), pinPoint("out", false, "value"));
    check(removedByDrag.isEmpty() && reconnected.isEmpty(), "dropping a picked-up wire back on its own input changes nothing");
    check(view.graphScene()->wires().first()->isVisible(), "a cancelled pick-up leaves the wire visible");
    // Esc cancels a drag
    {
        const int itemsBefore = view.graphScene()->items().size();
        asked = {};
        canvasDrop = false;
        const QPointF from = pinPoint("cnt", true, "value");
        QMouseEvent press(QEvent::MouseButtonPress, from, viewport->mapToGlobal(from.toPoint()), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(viewport, &press);
        check(view.graphScene()->items().size() == itemsBefore + 1, "a wire drag adds a temporary wire");
        key(viewport, Qt::Key_Escape);
        const auto *outIn = view.graphScene()->node("out")->pin(false, "value");
        check(view.graphScene()->items().size() == itemsBefore && outIn->highlight() == PinItem::Highlight::None,
              "Escape removes the temporary wire and clears the highlights");
        QMouseEvent release(QEvent::MouseButtonRelease, emptyPoint, viewport->mapToGlobal(emptyPoint.toPoint()), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(viewport, &release);
        check(asked.isEmpty() && !canvasDrop, "a cancelled drag emits nothing");
    }
    // moving a picked-up wire to another valid input
    {
        auto out2 = preview.makeNode("output", "out2", 320, 200);
        QJsonObject g2{{"nodes", QJsonArray{in, out, out2}}, {"edges", QJsonArray{edge("in", "text", "out", "value")}}};
        view.setDropValidator([&](const QJsonObject &e) { return preview.dropError(g2, e); });
        view.setGraph(g2);
        pump();
        QStringList order;
        QJsonObject gone, added, moving;
        QObject::disconnect(&view, &BlueprintView::disconnectRequested, nullptr, nullptr);
        QObject::disconnect(&view, &BlueprintView::connectRequested, nullptr, nullptr);
        QObject::connect(&view, &BlueprintView::disconnectRequested, [&](const QJsonObject &) { order << "disconnect"; });
        QObject::connect(&view, &BlueprintView::connectRequested, [&](const QJsonObject &) { order << "connect"; });
        QObject::connect(&view, &BlueprintView::wireMoved, [&](const QJsonObject &from, const QJsonObject &to) {
            order << "move";
            gone = from;
            added = to;
        });
        view.setDropValidator([&](const QJsonObject &e) {
            moving = view.movingEdge();
            return preview.dropError(g2, e);
        });
        drag(viewport, pinPoint("out", false, "value"), pinPoint("out2", false, "value"));
        check(order == QStringList({"move"}) && gone == edge("in", "text", "out", "value")
                  && added == edge("in", "text", "out2", "value"),
              "moving a picked-up wire to another input is one wireMoved(old, new), not a disconnect and connect");
        check(moving == edge("in", "text", "out", "value") && view.movingEdge().isEmpty(),
              "validators see the picked-up edge while it moves, and nothing after the drop");
        QObject::disconnect(&view, &BlueprintView::wireMoved, nullptr, nullptr);
        view.setDropValidator([&](const QJsonObject &e) { return preview.dropError(g, e); });
        view.setGraph(g);
        pump();
    }
    // wire selection and removal
    QStringList selected;
    QObject::connect(&view, &BlueprintView::nodeSelected, [&](const QString &id) { selected << id; });
    view.setSelection("cnt");
    selected.clear();
    QJsonObject removed;
    QObject::disconnect(&view, &BlueprintView::disconnectRequested, nullptr, nullptr);
    QObject::connect(&view, &BlueprintView::disconnectRequested, [&](const QJsonObject &e) { removed = e; });
    int deletes = 0;
    QObject::connect(&view, &BlueprintView::deleteRequested, [&](const QString &) { ++deletes; });
    click(viewport, viewPoint(view, view.graphScene()->wires().first()->path().pointAtPercent(0.5)));
    check(selected == QStringList{""} && view.selection().isEmpty(), "selecting a wire clears the node selection");
    key(viewport, Qt::Key_Delete);
    check(removed == edge("in", "text", "out", "value") && deletes == 0, "a selected wire is removed with Delete");
    click(viewport, viewPoint(view, view.graphScene()->node("cnt")->pos() + QPointF(40, 12)));
    removed = {};
    key(viewport, Qt::Key_Delete);
    check(view.selection() == "cnt" && removed.isEmpty() && deletes == 1, "selecting a node deselects the wire and Delete removes the node");
}
bool hasEdge(const QJsonObject &graph, const QJsonObject &wanted) {
    for (const auto &value : graph["edges"].toArray())
        if (value.toObject() == wanted) return true;
    return false;
}

void checkPanelCanvas(BlueprintPreview &preview) {
    BlueprintPanel panel(&preview);
    openHome(panel, preview);
    panel.resize(1120, 720);
    panel.show();
    pump();
    const auto example = preview.example();
    const auto id = example["id"].toString();
    preview.saveBlueprint(example);
    pump();
    openFromLibrary(panel, "Order intake");
    pump(100);
    const auto before = preview.saved();
    auto *view = panel.findChild<BlueprintView *>();
    check(view && view->isVisible(), "the editor shows the graphics canvas");
    if (!view || !view->isVisible()) return;
    view->fit();
    const QPointF centre(view->viewport()->width() / 2.0, view->viewport()->height() / 2.0);
    wheel(view->viewport(), centre, 120);
    std::optional<QPointF> empty;
    for (int y = 4; y < view->viewport()->height() && !empty; y += 12)
        for (int x = 4; x < view->viewport()->width(); x += 12)
            if (view->items(QPoint(x, y)).isEmpty()) {
                empty = QPointF(x, y);
                break;
            }
    if (empty) drag(view->viewport(), *empty, *empty + QPointF(40, 20));
    pump(200);
    check(empty && preview.saved() == before, "opening, fitting, zooming and panning never re-save the graph");
    view->fit();
    pump();
    const auto fitted = view->centerInGraph();
    view->revealNode(example["nodes"].toArray().first().toObject()["id"].toString());
    check(view->centerInGraph() == fitted, "revealing a node that is already in view keeps the camera");

    // Saved layouts space nodes 219px apart; at the node width no input pin may sit within reach of another
    // node's output pin, or pressing the output would pick up the input's wire instead.
    view->fit();
    pump();
    bool apart = true;
    for (auto *a : view->graphScene()->nodes())
        for (auto *b : view->graphScene()->nodes())
            for (auto *out : a->pins())
                for (auto *in : b->pins())
                    if (a != b && out->isOutput() && !in->isOutput())
                        apart &= QLineF(out->anchor(), in->anchor()).length() >= BlueprintStyle::pinHitRadius;
    check(apart, "no input pin in the example lies within the pin hit radius of another node's output pin");
    // An output that can replace an existing wire on its (occupied) input without dropping other wires,
    // at view points where each pin is the top-most item.
    const auto hitPoint = [&](const QString &node, bool output, const QString &port) -> std::optional<QPointF> {
        auto *item = view->graphScene()->node(node);
        auto *pin = item ? item->pin(output, port) : nullptr;
        if (!pin) return std::nullopt;
        const QPointF anchor = viewPoint(*view, pin->anchor());
        for (auto *hit : view->items(anchor.toPoint()))
            if (auto *top = dynamic_cast<PinItem *>(hit)) return top == pin ? std::optional(anchor) : std::nullopt;
        return std::nullopt;
    };
    const auto graph = preview.blueprint(id);
    QJsonObject replaced, added;
    std::optional<QPointF> from, to;
    for (const auto &edgeValue : graph["edges"].toArray()) {
        const auto existing = edgeValue.toObject();
        for (const auto &nodeValue : graph["nodes"].toArray()) {
            const auto node = nodeValue.toObject();
            for (const auto &portValue : node["out"].toArray()) {
                const auto candidate = edge(node["id"].toString(), portValue.toObject()["id"].toString(),
                                            existing["to"].toString(), existing["in"].toString());
                if (candidate["from"] == existing["from"] && candidate["out"] == existing["out"]) continue;
                int dropped = -1;
                if (preview.connectGraph(graph, candidate, &dropped).isEmpty() || dropped != 0) continue;
                from = hitPoint(candidate["from"].toString(), true, candidate["out"].toString());
                to = hitPoint(candidate["to"].toString(), false, candidate["in"].toString());
                if (!from || !to) continue;
                replaced = existing;
                added = candidate;
                break;
            }
            if (!added.isEmpty()) break;
        }
        if (!added.isEmpty()) break;
    }
    check(!added.isEmpty(), "the example has an occupied input another output can replace");
    if (added.isEmpty()) return;
    drag(view->viewport(), *from, *to);
    pump(50);
    const auto connected = preview.blueprint(id);
    check(hasEdge(connected, added) && !hasEdge(connected, replaced)
              && connected["edges"].toArray().size() == graph["edges"].toArray().size(),
          "dropping on an occupied input replaces its wire in the saved graph");

    WireItem *wire = nullptr;
    for (auto *item : view->graphScene()->wires())
        if (item->edge() == added) wire = item;
    check(wire, "the new wire is on the canvas");
    if (!wire) return;
    click(view->viewport(), viewPoint(*view, wire->path().pointAtPercent(0.5)));
    key(view->viewport(), Qt::Key_Delete);
    pump(50);
    const auto removed = preview.blueprint(id);
    check(!hasEdge(removed, added) && removed["edges"].toArray().size() == graph["edges"].toArray().size() - 1,
          "Delete removes the selected wire from the saved graph");
    preview.deleteBlueprint(id);

    // Moving a wire is one edit: one save, old edge replaced, and a declined prompt stores nothing.
    const auto openNamed = [&](const QJsonObject &blueprint) -> BlueprintView * {
        preview.saveBlueprint(blueprint);
        if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
        pump();
        openFromLibrary(panel, blueprint["name"].toString());
        pump(100);
        auto *opened = panel.findChild<BlueprintView *>();
        if (!opened || !opened->graphScene()->node("o2")) return nullptr;
        opened->fit();
        pump();
        return opened;
    };
    const auto pinAt = [](BlueprintView *v, const QString &node, bool output, const QString &port) {
        return viewPoint(*v, v->graphScene()->node(node)->pin(output, port)->anchor());
    };
    int saves = 0;
    QObject::connect(&preview, &BlueprintPreview::savedChanged, &panel, [&] { ++saves; });
    const auto cnt = preview.makeNode("count", "cnt", 0, 0), o2 = preview.makeNode("output", "o2", 320, 0),
               out = preview.makeNode("output", "out", 320, 200);
    auto moving = preview.connectGraph(QJsonObject{{"id", "move-check"}, {"name", "Move check"}, {"revision", 1},
                                                   {"nodes", QJsonArray{cnt, o2, out}}, {"edges", QJsonArray{}}},
                                       edge("cnt", "value", "o2", "value"));
    if (auto *v = openNamed(moving)) {
        saves = 0;
        drag(v->viewport(), pinAt(v, "o2", false, "value"), pinAt(v, "out", false, "value"));
        pump(50);
        const auto stored = preview.blueprint("move-check");
        check(saves == 1 && stored["edges"].toArray() == QJsonArray{edge("cnt", "value", "out", "value")},
              "moving a wire to another input saves once and replaces the old edge");
    } else check(false, "the move check graph opens in the editor");
    preview.deleteBlueprint("move-check");

    // No valid fixture graph makes a move drop wires (retyping touches only the dropped-on input), so the
    // prompt is reached through a stored graph with a stale, already incompatible edge on that input's node.
    auto stale = moving;
    stale["id"] = "move-decline";
    stale["name"] = "Move decline";
    auto staleNodes = stale["nodes"].toArray();
    staleNodes.append(preview.makeNode("count", "cnt2", 640, 200));
    stale["nodes"] = staleNodes;
    auto staleEdges = stale["edges"].toArray();
    staleEdges.append(edge("out", "value", "cnt2", "value"));
    stale["edges"] = staleEdges;
    int wouldDrop = 0;
    preview.connectGraph(QJsonObject{{"nodes", staleNodes}, {"edges", QJsonArray{staleEdges.at(1)}}},
                         edge("cnt", "value", "out", "value"), &wouldDrop);
    check(wouldDrop == 1, "the stale graph's move would drop one connection");
    if (auto *v = openNamed(stale)) {
        const auto storedBefore = preview.blueprint("move-decline");
        saves = 0;
        bool prompted = false;
        QTimer::singleShot(0, &panel, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                prompted = visibleText(*dialog, "This change will remove 1 incompatible connection.");
                dialog->reject();
            }
        });
        drag(v->viewport(), pinAt(v, "o2", false, "value"), pinAt(v, "out", false, "value"));
        pump(50);
        check(prompted && saves == 0 && preview.blueprint("move-decline") == storedBefore,
              "declining the remove-connections prompt for a moved wire leaves the stored graph unchanged");
        check(v->graphScene()->wires().size() == 2, "after a declined move the canvas shows the stored wires again");
    } else check(false, "the decline check graph opens in the editor");
    preview.deleteBlueprint("move-decline");
}

void checkOverlays(BlueprintPreview &preview) {
    BlueprintView view(preview);
    view.resize(900, 600);
    view.show();
    view.setGraph(preview.example());
    pump(50);
    const QStringList names = {"Add node", "Zoom in", "Zoom out", "Fit graph", "Show node library"};
    bool all = true;
    for (const auto &name : names) all &= visibleButton(view, name) != nullptr;
    check(all, "the bottom dock carries add, zoom and fit");
    check(!visibleButton(view, "Undo") && !visibleButton(view, "Redo"), "the dock has no undo or redo buttons");

    auto *mini = view.findChild<BlueprintMinimap *>();
    const QRect viewport = view.viewport()->geometry();
    check(mini && mini->isVisible() && mini->size() == QSize(180, 112)
              && (viewport.bottomRight() - mini->geometry().bottomRight()).manhattanLength() <= 32
              && viewport.right() - mini->geometry().right() <= 16 && viewport.bottom() - mini->geometry().bottom() <= 16,
          "the minimap sits in the bottom-right corner");
    FloatingPanel *dock = nullptr;
    for (auto *panel : view.findChildren<FloatingPanel *>())
        if (panel->isVisible()) dock = panel;
    const int shadow = FloatingPanel::shadowMargin();
    check(dock && qAbs(dock->geometry().center().x() - viewport.center().x()) <= 1
              && qAbs(viewport.bottom() - dock->geometry().adjusted(shadow, shadow, -shadow, -shadow).bottom() - 12) <= 1,
          "the dock is centred along the bottom edge");

    const auto c0 = view.centerInGraph();
    if (mini) click(mini, QPointF(10, 10));
    check(view.centerInGraph() != c0, "clicking the minimap moves the view");
    const int before = view.zoomPercent();
    if (auto *in = visibleButton(view, "Zoom in")) in->click();
    check(view.zoomPercent() > before, "Zoom in zooms");
    if (auto *out = visibleButton(view, "Zoom out")) out->click();
    check(view.zoomPercent() == before, "Zoom out undoes it");
    auto *label = visibleNamed<QLabel>(view, "Zoom level");
    check(label && label->text() == QString("%1%").arg(view.zoomPercent()), "the dock shows the zoom percentage");

    bool toggled = false, added = false;
    QObject::connect(&view, &BlueprintView::libraryToggled, [&](bool on) { toggled = on; });
    QObject::connect(&view, &BlueprintView::addNodeClicked, [&] { added = true; });
    if (auto *library = visibleButton(view, "Show node library")) library->click();
    if (auto *add = visibleButton(view, "Add node")) add->click();
    check(toggled && added, "the library toggle and Add node report to the view's signals");

    // No border: the body's edge pixels are the panel fill, like the pixels just inside them.
    if (dock) {
        // grab() is in device pixels, so sample at the scaled margin (QT_SCALE_FACTOR=2 doubles it).
        const QImage image = dock->grab().toImage();
        const qreal ratio = image.devicePixelRatio();
        const int m = qRound(FloatingPanel::shadowMargin() * ratio);
        const int inside = qRound(3 * ratio);
        const QColor fill(Theme::blueprintPanelFill());
        const int cx = image.width() / 2, cy = image.height() / 2;
        const QPoint topEdge(cx, m), topInside(cx, m + inside), leftEdge(m, cy), leftInside(m + inside, cy);
        const QPoint topOut(cx, m - 1), leftOut(m - 1, cy);
        const QColor border(Theme::surfaceBorder());
        check(image.pixelColor(topEdge) == fill && image.pixelColor(topInside) == fill
                  && image.pixelColor(leftEdge) == fill && image.pixelColor(leftInside) == fill,
              "a floating panel's edge pixels equal its fill");
        check(image.pixelColor(topOut) != border && image.pixelColor(leftOut) != border,
              "floating panels have no border line");
        const int pad = dock->contentsMargins().top() + dock->contentsMargins().bottom();
        check(dock->height() <= 32 + pad + 4, "the dock is not padded twice");
    }

    // The free area excludes visible side overlays and follows their visibility.
    auto *side = new QWidget;
    side->setFixedWidth(200);
    view.addOverlay(side, OverlayEdge::Left);
    pump(30);
    check(view.freeArea().left() >= 200 && view.freeArea().right() == view.viewport()->geometry().right(),
          "freeArea excludes a visible left overlay");
    side->hide();
    pump(30);
    check(view.freeArea() == view.viewport()->geometry(), "freeArea ignores a hidden overlay");
    view.resize(700, 500);
    pump(50);
    check(mini && view.viewport()->geometry().right() - mini->geometry().right() <= 16, "overlays follow a resize");
}
// The texts of the menu a button opens (the popup closes again).
QStringList menuTexts(QPushButton *button) {
    QStringList texts;
    if (!button) return texts;
    QTimer::singleShot(0, button, [&texts] {
        if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
            for (const auto *action : menu->actions())
                if (action->isVisible() && !action->isSeparator()) texts << action->text();
            menu->close();
        }
    });
    button->click();
    pump();
    return texts;
}

// A warning leaves the workflow ready to run: the bar counts it, a click goes to the node, and the node says why.
void checkWarningBar(BlueprintPreview &preview, const QString &captures) {
    Theme::setDark(true);
    auto file = preview.makeNode("input", "contract", 0, 0);
    file["name"] = "Contract";
    file["input_type"] = "file";
    auto output = preview.makeNode("output", "shown", 300, 0);
    output["name"] = "Shown";
    auto graph = QJsonObject{{"id", BlueprintPreview::id()}, {"name", "File straight through"}, {"revision", 1},
                             {"nodes", QJsonArray{file, output}}, {"edges", QJsonArray{}}};
    graph = preview.connectGraph(graph, {{"from", "contract"}, {"out", file["out"].toArray().first().toObject()["id"]},
                                         {"to", "shown"}, {"in", output["in"].toArray().first().toObject()["id"]}});
    preview.saveBlueprint(graph);
    BlueprintPanel panel(&preview);
    openHome(panel, preview);
    panel.resize(1120, 720);
    panel.show();
    pump();
    openFromLibrary(panel, "File straight through");
    pump(100);
    auto *view = panel.findChild<BlueprintView *>();
    auto *bar = panel.findChild<QWidget *>("blueprintTopBar");
    auto *validation = bar ? bar->findChild<QPushButton *>("blueprintValidation") : nullptr;
    check(validation && validation->accessibleName() == "Ready to run, 1 warning" && validation->toolTip().startsWith("Contract: "),
          "the bar counts a warning and still says ready to run");
    if (validation) validation->click();
    pump(320);
    check(view && view->selection() == "contract" && visibleText(panel, "the file's location, not its contents"),
          "clicking the warning selects the node, and its settings explain it");
    if (!captures.isEmpty())
        for (const bool dark : {true, false}) {
            Theme::setDark(dark);
            pump(60);
            panel.grab().save(QDir(captures).filePath(QString("blueprints-warning-%1.png").arg(dark ? "dark" : "light")));
        }
    Theme::setDark(true);
    QString error;
    const auto run = preview.start(preview.blueprint(graph["id"].toString()), "contract.pdf", {}, {}, {}, &error);
    check(!run.isEmpty() && error.isEmpty(), qUtf8Printable("a warning never stops a run " + error));
}

void checkShell(BlueprintPreview &preview, const QString &captures) {
    Theme::setDark(true);  // the captures are of the dark editor
    BlueprintPanel panel(&preview);
    openHome(panel, preview);
    panel.resize(1120, 720);
    panel.show();
    pump();
    const auto example = preview.example();
    preview.saveBlueprint(example);
    pump();
    openFromLibrary(panel, "Order intake");
    pump(100);
    auto *view = panel.findChild<BlueprintView *>();
    if (!view || !view->isVisible()) {
        check(false, "the shell check opens the example");
        return;
    }
    bool tabs = false;
    for (auto *tab : panel.findChildren<QTabWidget *>()) tabs |= tab->isVisible();
    check(!tabs && visibleButton(panel, "Build") && visibleNamed<QPushButton>(panel, "Run tab") && visibleButton(panel, "Run history")
              && visibleNamed<QPushButton>(panel, "Run"),
          "a segmented control replaces the editor tabs");
    auto *bar = panel.findChild<QWidget *>("blueprintTopBar");
    auto *validation = bar ? bar->findChild<QPushButton *>("blueprintValidation") : nullptr;
    const QRegularExpression issueCount("^\\d+ issues?$");
    check(bar && bar->isVisible() && visibleText(*bar, "Order intake") && validation && validation->isVisible()
              && (validation->accessibleName() == "Ready to run" || issueCount.match(validation->text()).hasMatch()),
          "the top bar shows the name and live validation");
    check(bar && view->isAncestorOf(bar), "in Build the top bar floats over the canvas");
    auto *inspector = panel.findChild<FloatingPanel *>("blueprintInspector");
    check(inspector && !inspector->isVisible(), "the inspector is hidden with nothing selected");

    const auto select = [&](const QString &id) {
        auto *item = view->graphScene()->node(id);
        if (item) click(view->viewport(), viewPoint(*view, item->sceneBoundingRect().center()));
        pump(50);
    };
    const auto first = example["nodes"].toArray().first().toObject()["id"].toString();
    select(first);
    const int sliding = inspector ? inspector->geometry().left() : 0;
    pump(320);
    const QRect viewport = view->viewport()->geometry();
    check(view->selection() == first && inspector && inspector->isVisible()
              && qAbs(viewport.right() - inspector->geometry().right()) <= 16,
          "selecting a node floats the inspector in on the right");
    check(inspector && sliding > inspector->geometry().left(), "the inspector slides in from the right edge");
    check(inspector && bar && inspector->geometry().top() >= bar->geometry().bottom() - 2 * FloatingPanel::shadowMargin(),
          "the inspector starts below the top bar");
    FloatingPanel *dock = view->findChild<FloatingPanel *>("blueprintDock");
    check(dock && inspector && dock->geometry().adjusted(16, 16, -16, -16).right()
                                   < inspector->geometry().adjusted(16, 16, -16, -16).left(),
          "the bottom dock stays clear of the inspector");
    if (!captures.isEmpty()) {
        QDir().mkpath(captures);
        pump(200);
        panel.grab().save(QDir(captures).filePath("blueprint-editor-shell-dark.png"));
    }

    const auto more = menuTexts(bar ? visibleNamed<QPushButton>(*bar, "More blueprint actions") : nullptr);
    check(more.contains("Edit details…") && more.contains("Duplicate") && more.contains("Delete blueprint…")
              && !more.contains("Back to Conversation") && !more.contains("Open in Conversation"),
          "the ⋯ menu holds blueprint actions");

    // The segmented control switches views; the bar sits above the other views' pages.
    if (auto *tests = visibleNamed<QPushButton>(panel, "Run tab")) tests->click();
    pump(50);
    check(!view->isVisible() && bar && bar->isVisible() && !view->isAncestorOf(bar) && visibleButton(panel, "Start run"),
          "the Run tab shows its page under the top bar");
    if (auto *history = visibleButton(panel, "Run history")) history->click();
    pump(50);
    check(bar && bar->isVisible() && visibleText(panel, "Run history") && !view->isVisible(), "Run history is reached from the top bar");
    if (auto *build = visibleButton(panel, "Build")) build->click();
    pump(50);
    check(view->isVisible() && bar && view->isAncestorOf(bar), "Build returns the bar to the canvas");

    // The library dock is the Left overlay, driven by the dock toggle.
    auto *library = visibleButton(*view, "Show node library");
    auto *tree = panel.findChild<BlueprintLibraryDock *>();
    if (library && !library->isChecked()) library->click();
    pump(50);
    check(library && library->isChecked() && tree && tree->isVisible() && view->isAncestorOf(tree),
          "the library toggle shows the node library over the canvas");
    auto *toolbar = library ? library->parentWidget() : nullptr;
    while (toolbar && !qobject_cast<FloatingPanel *>(toolbar)) toolbar = toolbar->parentWidget();
    const int toolbarX = toolbar ? toolbar->x() : -1;
    if (library) library->click();
    pump(50);
    check(tree && !tree->isVisible(), "the library toggle hides it again");
    check(toolbar && toolbar->x() == toolbarX, "the bottom toolbar stays still while the library opens and closes");
    if (library) library->click();
    pump(50);

    panel.resize(782, 628);
    pump(50);
    select(example["nodes"].toArray().at(1).toObject()["id"].toString());
    pump(50);
    check(view->freeArea().width() >= 240, "the compact window keeps a usable canvas beside the inspector");
    check(library && !library->isChecked() && tree && !tree->isVisible(),
          "a crowded compact canvas closes the library and unchecks its toggle");
    panel.resize(1120, 720);
    pump(50);
    check(library && !library->isChecked() && tree && !tree->isVisible(), "the library does not reopen by itself");
    panel.resize(782, 628);
    pump(50);
    const auto clipped = bar ? TextFit::clippedText(bar) : QStringList{"no top bar"};
    check(clipped.isEmpty(), qPrintable("the compact top bar shows its text in full" +
                                        (clipped.isEmpty() ? QString() : " — " + clipped.join("; "))));
    if (!captures.isEmpty()) {
        pump(200);
        panel.grab().save(QDir(captures).filePath("blueprint-editor-shell-compact-dark.png"));
    }
    // Live drafts add Publish and Reload; at the narrowest live check width the bar
    // folds the least important of them into the ⋯ menu instead of cutting text.
    if (auto *topBar = qobject_cast<BlueprintTopBar *>(bar)) {
        topBar->setActions(true, true);
        panel.resize(740, 620);
        pump(50);
        const auto crowded = TextFit::clippedText(bar);
        const auto folded = menuTexts(visibleNamed<QPushButton>(*bar, "More blueprint actions"));
        check(crowded.isEmpty() && visibleButton(*bar, "Publish")
                  && (visibleNamed<QPushButton>(*bar, "Discard draft edits") || folded.contains("Discard draft edits…")),
              qPrintable("a crowded bar folds actions into the ⋯ menu instead of cutting text" +
                         (crowded.isEmpty() ? QString() : " — " + crowded.join("; "))));
        topBar->setActions(false, false);
    } else check(false, "the top bar is a BlueprintTopBar");
    panel.resize(1120, 720);
    pump(50);

    if (auto *full = bar ? visibleNamed<QPushButton>(*bar, "Fullscreen canvas") : nullptr) full->click();
    pump(50);
    const bool fullscreen = view->window() != &panel && view->window()->isFullScreen() && bar
                            && view->window()->isAncestorOf(bar) && inspector && view->window()->isAncestorOf(inspector);
    if (auto *exit = bar ? visibleNamed<QPushButton>(*bar, "Exit fullscreen") : nullptr) exit->click();
    pump(50);
    check(fullscreen && view->window() == &panel && view->isVisible() && bar && view->isAncestorOf(bar),
          "the view, its panels and the top bar move into fullscreen and back");
    preview.deleteBlueprint(example["id"].toString());
}

// The library page, recent runs, and editor behaviour people rely on while building a graph.
void checkWorkspaceFixes(BlueprintPreview &preview, const QString &captures) {
    Theme::setDark(true);
    BlueprintPanel panel(&preview);
    openHome(panel, preview);
    panel.resize(1120, 720);
    panel.show();
    const auto cnt = preview.makeNode("count", "cnt", 0, 0);
    const auto out = preview.makeNode("output", "out", 320, 0);
    preview.saveBlueprint(QJsonObject{{"id", "fix-check"}, {"name", "Fix check"}, {"revision", 1},
                                      {"description", "Counts the items of a list."},
                                      {"nodes", QJsonArray{cnt, out}}, {"edges", QJsonArray{}}});
    preview.saveBlueprint(QJsonObject{{"id", "fix-other"}, {"name", "Second workflow"}, {"revision", 1},
                                      {"nodes", QJsonArray{cnt}}, {"edges", QJsonArray{}}});
    pump(50);
    const auto save = [&](QWidget &widget, const char *name) {
        if (captures.isEmpty()) return;
        QDir().mkpath(captures);
        widget.grab().save(QDir(captures).filePath(name));
    };
    for (const bool dark : {false, true}) {
        Theme::setDark(dark);
        pump(80);
        save(panel, dark ? "blueprints-library-list-dark.png" : "blueprints-library-list-light.png");
    }
    check(!visibleText(panel, "triage") && !visibleButton(panel, "Request triage example"), "the library has no request triage example");
    if (auto *search = visibleNamed<QLineEdit>(panel, "Search blueprints")) search->setText("second");
    pump(50);
    check(visibleText(panel, "Second workflow") && !visibleText(panel, "Fix check"), "searching the library narrows the list");
    if (auto *search = visibleNamed<QLineEdit>(panel, "Search blueprints")) search->clear();
    pump(50);
    // The list is a table like Models › Discover: heads over values, the whole row opens, ⋯ holds the actions.
    for (const int width : {782, 1120}) {
        panel.resize(width, 720);
        pump(50);
        QStringList heads;
        QList<int> left;
        for (auto *head : panel.findChildren<QLabel *>("hubColumnHead"))
            if (head->isVisible()) { heads << head->accessibleName(); left << head->mapTo(&panel, QPoint()).x(); }
        int misaligned = 0;
        auto *row = libraryRow(panel, "Fix check");
        const auto values = row ? row->findChildren<QLabel *>("hubRowValue") : QList<QLabel *>{};
        for (int i = 0; i < qMin(values.size(), left.size() - 1); ++i)
            misaligned += values[i]->mapTo(&panel, QPoint()).x() != left[i + 1];
        check(heads == QStringList{"Blueprint", "Nodes", "Revision", "Updated", "Last run", "Result"} && values.size() == 4 && !misaligned,
              qUtf8Printable(QString("a project's rows line up under their heads at %1px: %2").arg(width).arg(heads.join(", "))));
        check(row && row->mapTo(&panel, QPoint()).x() == 0 && row->width() == panel.width() && visibleText(*row, "Counts the items of a list.")
                  && visibleText(*row, "Not run"), "a row runs edge to edge and shows its description and result");
    }
    if (auto *row = libraryRow(panel, "Fix check")) {
        const QStringList wanted{"Open", "Run", "Duplicate", "Move to project"};
        const auto dots = useMenu(&panel, [&] { if (auto *more = visibleNamed<QPushButton>(*row, "Blueprint actions")) more->click(); });
        const auto right = useMenu(&panel, [&] { emit row->customContextMenuRequested(QPoint(40, 20)); });
        check(dots.mid(0, 4) == wanted && dots.last() == "Delete blueprint…" && right == dots,
              qUtf8Printable("a row's ⋯ and right-click offer the same actions: " + dots.join(", ")));
        row->setFocus();
        key(row, Qt::Key_Down);
        auto *next = qobject_cast<QFrame *>(panel.focusWidget());
        check(next && next != row && next->objectName() == "blueprintListRow", "the arrows move between rows");
        const auto focused = next ? next->accessibleName() : QString();
        preview.saveBlueprint(QJsonObject{{"id", "fix-draft"}, {"name", "A draft with a name long enough to run into the first column of numbers at a compact width"},
                                          {"revision", 0}, {"dirty", true}, {"nodes", QJsonArray{}}, {"edges", QJsonArray{}}});
        preview.saveBlueprint(QJsonObject{{"id", "fix-edited"}, {"name", "Edited workflow"}, {"revision", 2}, {"dirty", true},
                                          {"nodes", QJsonArray{cnt}}, {"edges", QJsonArray{}}});
        pump(50);
        next = qobject_cast<QFrame *>(panel.focusWidget());
        check(next && next->isVisible() && next->accessibleName() == focused, "a rebuilt list keeps the keyboard on its row");
        auto *draft = libraryRow(panel, "A draft");
        auto *edited = libraryRow(panel, "Edited workflow");
        check(draft && visibleText(*draft, "Draft") && visibleText(*draft, "No description") && !visibleText(*draft, "Unsaved edits")
                  && edited && visibleText(*edited, "Unsaved edits"), "a draft and unsaved edits are marked in their rows");
        const auto draftMenu = useMenu(&panel, [&] {
            if (auto *more = draft ? visibleNamed<QPushButton>(*draft, "Blueprint actions") : nullptr) more->click();
        });
        check(draftMenu.contains("Open") && !draftMenu.contains("Run"), "a draft has no Run action until it has a revision");
        for (const int size : {2, 1}) {
            QSettings().setValue("appearance/interfaceSize", size);
            Theme::applyPreferences();
            panel.resize(782, 720);
            pump(80);
            panel.showLibrary();
            pump(50);
            QStringList clipped;
            for (auto *label : panel.findChildren<QLabel *>())
                if (label->isVisible() && (label->objectName() == "hubRowValue" || label->objectName() == "hubColumnHead" || label->objectName() == "statusBadge")
                        && label->sizeHint().width() > label->width()) clipped << label->text();
            check(clipped.isEmpty(), qUtf8Printable(QString("a project's columns show their values whole at ") + TextFit::sizeName(size) + ": " + clipped.join(", ")));
            save(panel, size == 2 ? "blueprints-library-list-compact-large.png" : "blueprints-library-list-compact.png");
        }
        panel.resize(1120, 720);
        preview.deleteBlueprint("fix-draft");
        preview.deleteBlueprint("fix-edited");
        pump(50);
    }
    openFromLibrary(panel, "Fix check");
    pump(100);
    auto *view = panel.findChild<BlueprintView *>();
    auto *details = panel.findChild<BlueprintDetails *>();
    const bool opened = view && details && view->graphScene()->node("out");
    check(opened, "the fix check graph opens");
    if (!opened) return;

    // An open details window follows wires made and removed after it opened.
    click(view->viewport(), viewPoint(*view, view->graphScene()->node("out")->sceneBoundingRect().center()));
    key(view->viewport(), Qt::Key_I, {}, "i");
    pump(50);
    if (auto *tab = visibleNamed<QPushButton>(*details, "Inputs & outputs")) tab->click();
    pump();
    const bool unwired = visibleText(*details, "Not connected yet");
    const auto place = details->pos();
    emit view->connectRequested(edge("cnt", "value", "out", "value"));
    pump(50);
    check(unwired && details->isVisible() && details->pos() == place && visibleText(*details, "Wired from")
              && !visibleText(*details, "Not connected yet"),
          "node details show a connection made while they are open, on the same tab and spot");
    emit view->disconnectRequested(edge("cnt", "value", "out", "value"));
    pump(50);
    check(visibleText(*details, "Not connected yet"), "node details show a removed connection");
    details->hide();

    // Dropping a node near the right edge, where the inspector then opens, must not move the camera.
    emit view->nodeSelected({});
    pump(300);
    const auto centre = view->centerInGraph();
    const int zoom = view->zoomPercent();
    QMimeData mime;
    mime.setData(BlueprintStyle::entryMimeType, BlueprintLibraryDock::Entry{"parse-json", {}, {}, {}}.toJson());
    const QPointF at(view->viewport()->width() - 120, view->viewport()->height() - 200);
    const auto enter = dragEnterEvent(at, Qt::CopyAction, &mime);
    QCoreApplication::sendEvent(view->viewport(), enter.get());
    QDropEvent drop(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(view->viewport(), &drop);
    pump(300);
    check(preview.blueprint("fix-check")["nodes"].toArray().size() == 3 && view->centerInGraph() == centre
              && view->zoomPercent() == zoom,
          "dropping a node from the library leaves the camera where it was");

    auto *details2 = panel.findChild<BlueprintInspector *>();
    bool hasOperationPicker = false;
    if (details2)
        for (auto *label : details2->findChildren<QLabel *>()) hasOperationPicker |= label->text() == "What it does";
    check(details2 && !hasOperationPicker, "the inspector has no What it does field");

    preview.deleteBlueprint("fix-check");
    preview.deleteBlueprint("fix-other");

    // Enter runs from the Run input; Shift+Enter is a new line.
    auto example = preview.example();
    example["id"] = "fix-run";
    example["name"] = "Fix run";
    preview.saveBlueprint(example);
    if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
    pump(50);
    openFromLibrary(panel, "Fix run");
    pump(100);
    if (auto *bar = panel.findChild<BlueprintTopBar *>())
        if (auto *tests = visibleNamed<QPushButton>(*bar, "Run tab")) tests->click();
    pump(50);
    auto *input = visibleNamed<QPlainTextEdit>(panel, "Run input");
    check(input, "the Run tab shows the run input");
    if (input) {
        const auto before = input->toPlainText();
        input->moveCursor(QTextCursor::End);
        key(input, Qt::Key_Return, Qt::ShiftModifier, "\n");
        const bool newline = input->toPlainText().size() == before.size() + 1 && preview.runs("fix-run").isEmpty();
        input->setPlainText(before.isEmpty() ? QString("Order") : before);
        key(input, Qt::Key_Return, {}, "\n");
        pump(50);
        check(newline && preview.runs("fix-run").size() == 1, "Enter in the run input starts the run and Shift+Enter adds a line");
    }
    if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
    pump(50);
    bool listed = false, updated = false;
    QTimer::singleShot(100, &panel, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        listed = visibleText(*dialog, "Fix run") && visibleText(*dialog, "Running");
        const auto runs = preview.runs("fix-run");
        if (!runs.isEmpty()) waitForState(preview, runs.first().toObject()["id"].toString(), "passed");
        pump(50);
        updated = visibleText(*dialog, "Completed") && !visibleText(*dialog, "Running");
        save(*dialog, "blueprints-recent-runs-dark.png");
        dialog->reject();
    });
    if (auto *recent = visibleButton(panel, "Recent runs")) recent->click();
    check(listed && updated, "Recent runs updates while it is open");
    pump(250);
    check(libraryRow(panel, "Fix run") && visibleText(*libraryRow(panel, "Fix run"), "Completed"), "the library row shows the newest run result");

    // Opening or closing a step of an inspected run never paints the steps at a size they do not keep.
    openFromLibrary(panel, "Fix run");
    pump(100);
    if (auto *bar = panel.findChild<BlueprintTopBar *>())
        if (auto *history = visibleButton(*bar, "Run history")) history->click();
    pump(100);
    if (auto *inspect = visibleButton(panel, "Inspect")) inspect->click();
    pump(200);
    QList<QPushButton *> steps;
    for (auto *step : panel.findChildren<QPushButton *>("blueprintStep"))
        if (step->isVisible()) steps << step;
    struct Frames : QObject {
        QHash<QObject *, QList<QRect>> cards;  // every geometry each card was painted with
        bool headersMoved = false;
        bool eventFilter(QObject *object, QEvent *event) override {
            auto *card = qobject_cast<QWidget *>(object);
            if (event->type() == QEvent::Paint && card && card->objectName() == "blueprintStepCard") {
                cards[card] << card->geometry();
                headersMoved |= card->findChild<QPushButton *>("blueprintStep")->y() != 0;
            }
            return false;
        }
    };
    bool steady = steps.size() > 3;
    QStringList why;
    if (!steady) why << QString("only %1 steps").arg(steps.size());
    const auto toggle = [&](QPushButton *step) {
        QHash<QObject *, QRect> before;
        for (auto *each : steps) before[each->parentWidget()] = each->parentWidget()->geometry();
        Frames frames;
        qApp->installEventFilter(&frames);
        click(step, step->rect().center());
        pump(50);
        qApp->removeEventFilter(&frames);
        steady &= !frames.headersMoved;
        if (frames.headersMoved) why << "a step header moved inside its card";
        for (auto it = frames.cards.cbegin(); it != frames.cards.cend(); ++it)
            for (const auto &painted : it.value())
                if (painted != before[it.key()] && painted != qobject_cast<QWidget *>(it.key())->geometry()) {
                    steady = false;
                    const QRect now = qobject_cast<QWidget *>(it.key())->geometry();
                    why << QString("card painted at %1x%2+%3+%4, before %5x%6, now %7x%8").arg(painted.width())
                               .arg(painted.height()).arg(painted.x()).arg(painted.y()).arg(before[it.key()].width())
                               .arg(before[it.key()].height()).arg(now.width()).arg(now.height());
                }
    };
    for (auto *step : steps) toggle(step);
    if (auto *trace = panel.findChild<QScrollArea *>("blueprintRunDetails")) {
        steady &= trace->verticalScrollBar()->maximum() > 0;  // otherwise nothing could be squeezed
        if (trace->verticalScrollBar()->maximum() <= 0)
            why << QString("the run trace does not scroll (viewport %1 px high)").arg(trace->viewport()->height());
        trace->verticalScrollBar()->setValue(trace->verticalScrollBar()->maximum() / 2);
        pump(50);
    }
    save(panel, "blueprints-inspected-run-dark.png");
    for (auto *step : steps) toggle(step);
    check(steady, "opening and closing the steps of an inspected run paints no squeezed or shifted frame");
    for (const auto &reason : why.mid(0, 6)) fprintf(stderr, "[blueprint-editor]   %s\n", qPrintable(reason));
    if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
    pump(50);
    preview.deleteBlueprint("fix-run");

    // The dashes of a running wire travel from the output to the input.
    BlueprintView wires(preview);
    wires.setGraph(QJsonObject{{"id", "dash"}, {"nodes", QJsonArray{cnt, out}},
                               {"edges", QJsonArray{edge("cnt", "value", "out", "value")}}});
    if (!wires.graphScene()->wires().isEmpty()) {
        auto *wire = wires.graphScene()->wires().first();
        wire->setActive(true);
        const QRectF line = wire->path().boundingRect();
        const int width = int(line.width()) - 20;
        const auto shot = [&] {
            QImage image(width, 1, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::black);
            QPainter painter(&image);
            painter.translate(-line.left() - 10, 0.5 - line.center().y());
            wire->paint(&painter, nullptr, nullptr);
            return image;
        };
        const auto a = shot();
        pump(130);
        const auto b = shot();
        int best = 0;
        qint64 least = -1;
        for (int shift = -5; shift <= 5; ++shift) {
            qint64 error = 0;
            for (int x = 6; x < width - 6; ++x) error += qAbs(qGray(b.pixel(x, 0)) - qGray(a.pixel(x - shift, 0)));
            if (least < 0 || error < least) { least = error; best = shift; }
        }
        check(best > 0, "the dashes of a running wire move from the output to the input");
    }

    // The system prompt follows the response format and keeps what the person wrote.
    BackendClient offline;
    BlueprintPreview live(offline, nullptr);
    const auto node = live.makeNode("generate", "m", 0, 0);
    BlueprintBindingFields fields(live, QJsonObject{{"nodes", QJsonArray{node}}}, node);
    auto *response = fields.findChild<QComboBox *>();
    for (auto *combo : fields.findChildren<QComboBox *>()) if (combo->accessibleName() == "Response format") response = combo;
    QPlainTextEdit *prompt = fields.findChild<QPlainTextEdit *>();
    const auto set = [&](const char *format) { response->setCurrentIndex(response->findData(format)); };
    set("json");
    prompt->setPlainText("You are terse. Return only the requested JSON value.");
    set("text");
    const auto asText = fields.node()["prompt"].toString();
    set("json");
    check(asText.startsWith("You are terse.") && asText.contains("plain text") && !asText.contains("Return only")
              && fields.node()["prompt"] == "You are terse. Return only the requested JSON value.",
          "changing the response format changes the system prompt's format instruction only");
}
}  // namespace

void checkFieldWidgets(BlueprintPreview &preview) {
    const auto input = preview.makeNode("input", "in", 0, 0);
    BlueprintNodeFields fields(preview, "input", input);
    fields.show();
    pump();
    int edits = 0;
    QObject::connect(&fields, &BlueprintNodeFields::edited, [&] { ++edits; });
    auto *name = visibleNamed<QLineEdit>(fields, "Output port name");
    if (name) {
        name->setText("Payload");
        name->setModified(true);
        emit name->editingFinished();
    }
    check(name && fields.node()["out"].toArray().first().toObject()["name"] == "Payload" && fields.error().isEmpty()
              && edits == 1,
          "node fields edit a port name outside the dialog and report the commit");
    check(!fields.portsChanged(), "renaming a port is not a port change");
    auto *type = visibleNamed<QComboBox>(fields, "Output port type");
    if (type) type->setCurrentIndex(type->findData("object"));
    check(type && fields.portsChanged() && edits == 2, "changing a port type is reported as a port change");
    if (name) {
        name->setText("");
        name->setPlaceholderText("");
    }
    check(fields.node().isEmpty() == !fields.error().isEmpty(), "node() is empty exactly when error() explains why");

    QJsonObject model;
    for (const auto &value : preview.example()["nodes"].toArray())
        if (!value.toObject()["model"].toString().isEmpty()) { model = value.toObject(); break; }
    BlueprintBindingFields binding(preview, preview.example(), model);
    binding.show();
    pump();
    QComboBox *models = nullptr;
    for (auto *combo : binding.findChildren<QComboBox *>())
        if (combo->findData(model["model"].toString()) >= 0) { models = combo; break; }
    const int other = models ? (models->currentIndex() + 1) % qMax(1, models->count()) : -1;
    if (models && models->count() > 1) models->setCurrentIndex(other);
    check(models && models->count() > 1 && binding.node()["model"] != model["model"]
              && binding.node()["model"] == models->itemData(other).toString(),
          "binding fields change the checkpoint");

    auto dataset = preview.makeNode("dataset-rows", "rows", 0, 0);
    BlueprintDatasetFields rows(preview, dataset);
    rows.show();
    pump();
    auto *text = rows.findChild<QPlainTextEdit *>();
    if (text) text->setPlainText("[{\"a\": 1}]");
    check(text && rows.node()["setting"] == "[{\"a\": 1}]" && rows.error().isEmpty(),
          "dataset fields edit inline rows");
    if (text) text->setPlainText("not json");
    check(!rows.error().isEmpty(), "dataset fields explain invalid rows");
}

void checkInspector(BlueprintPreview &preview) {
    Theme::setDark(true);
    BlueprintPanel panel(&preview);
    openHome(panel, preview);
    panel.resize(1120, 720);
    panel.show();
    pump();
    const auto in = preview.makeNode("input", "in", 0, 0), out = preview.makeNode("output", "out", 320, 0),
               p = preview.makeNode("parse-json", "p", 0, 240), f = preview.makeNode("field", "f", 320, 240);
    const QJsonObject graph{{"id", "inspect-check"}, {"name", "Inspector check"}, {"revision", 1},
        {"nodes", QJsonArray{in, out, p, f}},
        {"edges", QJsonArray{edge("in", "text", "out", "value"), edge("p", "value", "f", "value")}}};
    preview.saveBlueprint(graph);
    if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
    pump();
    openFromLibrary(panel, "Inspector check");
    pump(100);
    auto *view = panel.findChild<BlueprintView *>();
    auto *inspector = panel.findChild<BlueprintInspector *>();
    const bool opened = view && inspector && view->graphScene()->node("f");
    check(opened, "the inspector check graph opens");
    if (!opened) return;
    view->fit();
    pump();
    const auto stored = [&] { return preview.blueprint("inspect-check"); };
    const auto storedNode = [&](const QString &id) {
        for (const auto &value : stored()["nodes"].toArray())
            if (value.toObject()["id"] == id) return value.toObject();
        return QJsonObject{};
    };
    const auto select = [&](const QString &id) {
        click(view->viewport(), viewPoint(*view, view->graphScene()->node(id)->sceneBoundingRect().center()));
        pump(50);
    };
    const auto answer = [&](bool accept) {
        QTimer::singleShot(0, &panel, [accept] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                if (auto *save = accept ? visibleButton(*dialog, "Save changes") : nullptr) save->click();
                else dialog->reject();
            }
        });
    };
    const auto field = [&](const char *name) { return visibleNamed<QLineEdit>(*inspector, name); };

    select("in");
    check(inspector->nodeId() == "in" && inspector->isVisible(), "selecting a node shows it in the inspector");
    if (auto *name = field("Output port name")) {
        name->setText("Payload");
        name->setModified(true);
        emit name->editingFinished();
        pump(50);
    }
    check(storedNode("in")["out"].toArray().first().toObject()["name"] == "Payload",
          "editing a field in the inspector saves through changeNode");
    const auto buttons = panel.findChildren<QPushButton *>();
    check(std::none_of(buttons.cbegin(), buttons.cend(), [](auto *b) { return b->isVisible() && b->text() == "Configure…"; }),
          "the inspector edits in place with no Configure button");

    select("p");
    const auto changeType = [&](bool accept) {
        auto *type = visibleNamed<QComboBox>(*inspector, "Output port type");
        if (!type) return false;
        answer(accept);
        type->setCurrentIndex(type->findData("text"));
        pump(50);
        return true;
    };
    const auto before = stored();
    check(changeType(false) && stored() == before, "a port change that breaks wires asks first and Cancel keeps everything");
    auto *reverted = visibleNamed<QComboBox>(*inspector, "Output port type");
    check(reverted && reverted->currentData() == "object", "declining the change puts the inspector back");
    const auto hasEdge = [&](const QJsonObject &e) { return stored()["edges"].toArray().contains(e); };
    check(changeType(true) && !hasEdge(edge("p", "value", "f", "value"))
              && storedNode("p")["out"].toArray().first().toObject()["type"] == "text",
          "accepting drops the broken wire");

    select("out");
    QPushButton *disconnect = nullptr;
    for (auto *button : inspector->findChildren<QPushButton *>())
        if (button->isVisible() && button->accessibleName().startsWith("Disconnect ")) disconnect = button;
    if (disconnect) disconnect->click();
    pump(50);
    check(disconnect && !hasEdge(edge("in", "text", "out", "value")), "Disconnect removes a wire from the inspector");

    // Typing that was never committed belongs to the node it was typed for.
    select("in");
    const auto outBefore = storedNode("out");
    if (auto *name = field("Output port name")) {
        name->setText("Draft");
        name->setModified(true);
    }
    select("out");
    pump(50);
    check(storedNode("in")["out"].toArray().first().toObject()["name"] == "Draft" && storedNode("out") == outBefore
              && inspector->nodeId() == "out",
          "an edit commits to the node it was typed for when selection moves");
    select("in");
    if (auto *name = field("Output port name")) {
        name->setText("Gone");
        name->setModified(true);
    }
    confirmDelete(&panel);
    key(view->viewport(), Qt::Key_Delete);
    pump(80);
    check(storedNode("in").isEmpty() && storedNode("out") == outBefore, "an edit on a deleted node is dropped");
    preview.deleteBlueprint("inspect-check");
}

// What a beginner types finds the node first, where Enter adds it.
void checkNodeSearch() {
    BackendClient offline;
    BlueprintPreview live(offline, nullptr);
    const auto results = [&](const QString &query) {
        QStringList found;
        for (const auto &[group, entries] : BlueprintLibraryDock::groups(live, query, {}))
            for (const auto &entry : entries) found << entry.operation;
        return found;
    };
    const QList<QPair<QString, QString>> wanted{
        {"pdf", "search"}, {"search my documents", "search"}, {"find", "search"}, {"ask my pdf", "search"},
        {"contract", "search"}, {"rag", "search"}, {"docs", "search"}, {"question", "input"}, {"user input", "input"},
        {"ask a question", "input"}, {"text box", "input"}, {"if", "branch"}, {"condition", "branch"},
        {"loop", "for-each"}, {"repeat", "for-each"}, {"for each", "for-each"}, {"ai", "generate"}, {"chat", "generate"},
        {"llm", "generate"}, {"translate", "generate"}, {"translate to hindi", "generate"}, {"rewrite", "generate"},
        {"think", "reason"}, {"show answer", "output"}, {"result", "output"}, {"folder", "read-files"},
        {"read files", "read-files"}, {"save file", "write-file"}, {"math", "calculate"}, {"today", "now"},
        {"website", "open"}, {"terminal", "run-command"}, {"fine tune", "train-lora"}, {"regex", "extract"},
        {"average", "summarize"}, {"fixed text", "constant"}};
    for (const auto &[query, operation] : wanted) {
        const auto found = results(query);
        check(found.value(0) == operation,
              qUtf8Printable(QString("searching \"%1\" puts %2 first (%3)").arg(query, operation, found.mid(0, 3).join(", "))));
    }
    check(results("pdf").contains("read-files"), "pdf also finds Read files");
    check(results("summarize").contains("generate"), "summarize also finds the model step");
    check(!results("ai").contains("constant") && !results("ai").contains("compare"), "ai does not match inside other words");
    check(results("zebra").isEmpty(), "a word no node knows finds nothing");
    // Dropping a wire narrows the nodes; the best of those still comes first.
    const auto some = BlueprintLibraryDock::groups(live, "pdf", {}, [](const BlueprintLibraryDock::Entry &entry) {
        return entry.operation != "search";
    });
    check(!some.isEmpty() && some.first().second.first().operation == "read-files", "left-out nodes do not decide the order");
    for (const auto &[group, entries] : BlueprintLibraryDock::groups(live, {}, {}))
        for (const auto &entry : entries)
            if (!entry.operation.isEmpty() && results(live.operation(entry.operation)["label"].toString()).value(0) != entry.operation)
                check(false, qUtf8Printable("searching a node's own name finds it first: " + entry.operation));
}

void checkLibrary(BlueprintPreview &preview) {
    Theme::setDark(true);
    using Entry = BlueprintLibraryDock::Entry;
    const auto all = BlueprintLibraryDock::groups(preview, {}, {});
    bool legacy = false;
    QHash<QString, QStringList> ops;
    for (const auto &[group, entries] : all)
        for (const auto &entry : entries) {
            legacy |= QStringList{"selector", "extractor", "lookup", "pricing", "tool"}.contains(entry.operation);
            ops[group] << entry.operation;
        }
    check(!all.isEmpty() && !legacy, "legacy operations never appear in the library");
    {
        // Retired in the node inventory decisions: hidden from the library and quick-add search,
        // in fixture and live catalogs, while older graphs that use them still draw.
        BackendClient offline;
        BlueprintPreview live(offline, nullptr);
        bool retiredListed = false, retiredFound = false;
        for (auto *catalog : {&preview, &live}) {
            for (const auto &[group, entries] : BlueprintLibraryDock::groups(*catalog, {}, {}))
                for (const auto &entry : entries)
                    retiredListed |= QStringList{"pass", "format", "lora", "pi-reply", "agent"}.contains(entry.operation);
            for (const QString query : {"pass", "format", "lora", "Attach trained", "Retired Pi"})
                for (const auto &[group, entries] : BlueprintLibraryDock::groups(*catalog, query, {}))
                    for (const auto &entry : entries)
                        retiredFound |= QStringList{"pass", "format", "lora", "pi-reply"}.contains(entry.operation);
        }
        check(!retiredListed, "Pass through, Format as text, the Adapter node and agent steps are not in the library");
        check(!retiredFound, "quick-add search finds none of the retired operations");
        QJsonArray modelIn;
        for (const auto &value : live.fixtures()["operations"].toArray())
            if (value.toObject()["id"] == "generate") modelIn = value.toObject()["in"].toArray();
        check(!modelIn.isEmpty() && std::none_of(modelIn.cbegin(), modelIn.cend(), [](const auto &port) {
                  return port.toObject()["type"] == "adapter-ref"; }),
              "new Model nodes have no LoRA adapter pin; the adapter is chosen in the binding");
        auto oldAdapter = live.makeNode("lora", "old-lora", 0, 0);
        auto oldPass = live.makeNode("pass", "old-pass", 0, 140);
        BlueprintScene scene(live);
        scene.setGraph(QJsonObject{{"id", "old"}, {"nodes", QJsonArray{oldAdapter, oldPass}}, {"edges", QJsonArray{}}});
        check(!oldAdapter.isEmpty() && !oldPass.isEmpty() && scene.node("old-lora") && scene.node("old-pass"),
              "an older graph with an Adapter node and a Pass through node still draws both");
    }
    check(ops["sources"].contains("input") && ops["sources"].contains("dataset-rows") && ops["transform"].contains("count"),
          "operations are grouped by family");
    const auto json = BlueprintLibraryDock::groups(preview, "parse text", {});
    check(!json.isEmpty() && json.first().second.first().operation == "parse-json",
          "search ranks a match in the name above one in the description");
    checkNodeSearch();
    const auto transforms = BlueprintLibraryDock::groups(preview, {}, "transform");
    check(transforms.size() == 1 && transforms.first().first == "transform", "a family chip shows only that family");
    const bool hadSaved = !preview.nodeLibrary().isEmpty();
    preview.saveNodeTemplate("Object input", preview.makeNode("input", "saved-in", 0, 0));
    const auto withSaved = BlueprintLibraryDock::groups(preview, {}, {});
    check(!hadSaved && withSaved.last().first == BlueprintLibraryDock::savedGroup && withSaved.last().second.size() == 1
              && withSaved.last().second.first().savedName == "Object input",
          "saved nodes form a Saved group");
    const Entry roundTrip = Entry::fromJson(withSaved.last().second.first().toJson());
    check(roundTrip.savedId == withSaved.last().second.first().savedId && !roundTrip.savedNode.isEmpty(),
          "a library entry survives the drag payload");

    BlueprintPanel panel(&preview);
    openHome(panel, preview);
    panel.resize(1120, 720);
    panel.show();
    pump();
    preview.saveBlueprint(QJsonObject{{"id", "library-check"}, {"name", "Library check"}, {"revision", 1},
                                      {"nodes", QJsonArray{preview.makeNode("output", "out", 0, 0)}}, {"edges", QJsonArray{}}});
    if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
    pump();
    openFromLibrary(panel, "Library check");
    pump(100);
    auto *view = panel.findChild<BlueprintView *>();
    auto *dock = panel.findChild<BlueprintLibraryDock *>();
    const bool opened = view && dock && dock->isVisible() && view->graphScene()->node("out");
    check(opened, "the library check graph opens with the dock shown");
    if (!opened) return;
    const auto stored = [&] { return preview.blueprint("library-check")["nodes"].toArray(); };
    const auto added = [&](const QString &op) {
        for (const auto &value : stored())
            if (value.toObject()["operation"] == op) return value.toObject();
        return QJsonObject{};
    };
    // Descriptions use the room the dock gives them, with an ellipsis when it is not enough.
    int shortened = 0;
    QStringList cut;
    for (auto *label : dock->findChildren<QLabel *>("cardMeta")) {
        if (!label->isVisible() || !label->parentWidget() || label->parentWidget()->objectName() != "blueprintLibraryRow") continue;
        if (label->text().endsWith(QStringLiteral("…"))) ++shortened;
        if (label->fontMetrics().horizontalAdvance(label->text()) > label->contentsRect().width()) cut << label->text();
    }
    check(shortened > 0 && cut.isEmpty(), qUtf8Printable("library descriptions end in an ellipsis, never mid-letter: " + cut.join(" | ")));
    QWidget *parseRow = nullptr;
    for (auto *frame : dock->findChildren<QFrame *>("blueprintLibraryRow"))
        if (frame->isVisible() && frame->accessibleName() == "Add Parse JSON") parseRow = frame;
    if (parseRow) click(parseRow, QRectF(parseRow->rect()).center());
    pump(50);
    const auto parse = added("parse-json");
    const auto centre = parse.isEmpty() ? QPointF() : BlueprintScene::nodeRect(parse).center();
    check(parseRow && !parse.isEmpty() && stored().size() == 2 && view->selection() == parse["id"].toString()
              && view->freeArea().contains(view->mapFromScene(centre)),
          "clicking a library row adds the node at once, selected, in the free canvas");

    QMimeData mime;
    mime.setData(BlueprintStyle::entryMimeType, Entry{"count", {}, {}, {}}.toJson());
    // A free corner of the canvas, clear of the nodes already there.
    const QPointF at = QPointF(view->freeArea().topLeft()) + QPointF(24, 24);
    const auto target = view->mapToScene(at.toPoint());
    const auto enter = dragEnterEvent(at, Qt::CopyAction, &mime);
    QCoreApplication::sendEvent(view->viewport(), enter.get());
    QDropEvent drop(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(view->viewport(), &drop);
    pump(50);
    const auto count = added("count");
    check(!count.isEmpty() && QLineF(QPointF(count["x"].toDouble(), count["y"].toDouble()), target).length() <= 40,
          "dragging a row drops the node there");

    QListWidget *list = nullptr;
    for (auto *candidate : dock->findChildren<QListWidget *>())
        if (candidate->accessibleName() == "Workflow nodes") list = candidate;
    if (auto *tab = visibleButton(*dock, "In this workflow")) tab->click();
    pump();
    bool needsInput = false;
    for (int i = 0; list && i < list->count(); ++i)
        if (list->item(i)->data(Qt::UserRole) == "out") needsInput = list->item(i)->text().contains("needs input");
    check(list && list->isVisible() && list->count() == 3 && needsInput,
          "In this workflow lists the graph's nodes and what needs input");
    for (int i = 0; list && i < list->count(); ++i)
        if (list->item(i)->data(Qt::UserRole) == "out") list->setCurrentRow(i);
    pump(50);
    check(view->selection() == "out", "clicking a workflow row selects that node");

    view->setFocus();
    QShortcutEvent shortcut(QKeySequence(Qt::Key_Slash), 0);
    for (auto *candidate : panel.findChildren<QShortcut *>())
        if (candidate->key() == QKeySequence(Qt::Key_Slash)) QCoreApplication::sendEvent(candidate, &shortcut);
    pump();
    auto *search = visibleNamed<QLineEdit>(*dock, "Search nodes");
    check(search && search->isVisible(), "/ opens the library search");
    for (const auto &value : preview.nodeLibrary()) preview.removeNodeTemplate(value.toObject()["id"].toString());
    preview.deleteBlueprint("library-check");
}

void checkQuickAdd(BlueprintPreview &preview) {
    Theme::setDark(true);
    BlueprintPanel panel(&preview);
    openHome(panel, preview);
    panel.resize(1120, 720);
    panel.show();
    pump();
    preview.saveBlueprint(QJsonObject{{"id", "quick-check"}, {"name", "Quick add check"}, {"revision", 1},
                                      {"nodes", QJsonArray{preview.makeNode("count", "cnt", 0, 0)}}, {"edges", QJsonArray{}}});
    if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
    pump();
    openFromLibrary(panel, "Quick add check");
    pump(100);
    auto *view = panel.findChild<BlueprintView *>();
    const bool opened = view && view->graphScene()->node("cnt");
    check(opened, "the quick-add check graph opens");
    if (!opened) return;
    const auto stored = [&] { return preview.blueprint("quick-check"); };
    const auto nodesOf = [&](const QString &op) {
        QJsonArray found;
        for (const auto &value : stored()["nodes"].toArray())
            if (value.toObject()["operation"] == op) found.append(value);
        return found;
    };
    const auto menu = [&] { return panel.findChild<BlueprintQuickAdd *>(); };
    const auto search = [&] { return menu() ? menu()->findChild<QLineEdit *>() : nullptr; };
    const auto press = [&](int keyCode, Qt::KeyboardModifiers modifiers = {}) {
        if (auto *field = search()) {
            QKeyEvent event(QEvent::KeyPress, keyCode, modifiers);
            QCoreApplication::sendEvent(field, &event);
        }
        pump(50);
    };
    const auto rows = [&] {
        QStringList texts;
        if (auto *list = menu() ? menu()->findChild<QListWidget *>() : nullptr)
            for (int i = 0; i < list->count(); ++i)
                if (list->item(i)->flags() & Qt::ItemIsSelectable) texts << list->item(i)->text();
        return texts;
    };

    // An empty spot below the node, away from the floating panels.
    const auto node = view->graphScene()->node("cnt")->sceneBoundingRect();
    const QPoint empty = view->mapFromScene(node.bottomLeft() + QPointF(0, 120));
    QCursor::setPos(view->viewport()->mapToGlobal(empty));
    pump();
    key(view->viewport(), Qt::Key_Space, {}, " ");
    pump(50);
    const bool shown = menu() && menu()->isVisible();
    check(shown && search() && panel.window()->focusWidget() == search() && menu()->geometry().adjusted(-24, -24, 24, 24).contains(empty),
          "Space opens quick-add at the cursor with the search focused");
    if (search()) search()->setText("count");
    press(Qt::Key_Return);
    const auto counts = nodesOf("count");
    check(counts.size() == 2 && view->selection() == counts.last().toObject()["id"].toString() && !menu()->isVisible(),
          "Enter adds the highlighted node and selects it");

    key(view->viewport(), Qt::Key_Space, {}, " ");
    pump(50);
    const int before = stored()["nodes"].toArray().size();
    press(Qt::Key_Escape);
    check(menu() && !menu()->isVisible() && stored()["nodes"].toArray().size() == before,
          "Esc closes quick-add without adding");

    // A wire from the Count output (an integer) only offers nodes that can take it.
    view->fit();
    pump();
    auto *cnt = view->graphScene()->node("cnt");
    const auto from = viewPoint(*view, cnt->pin(true, "value")->anchor());
    const auto spot = viewPoint(*view, cnt->sceneBoundingRect().topRight() + QPointF(160, -140));
    drag(view->viewport(), from, spot);
    pump(50);
    const auto offered = rows();
    check(menu() && menu()->isVisible() && !offered.isEmpty() && !offered.contains(preview.operation("count")["label"].toString())
              && offered.contains(preview.operation("output")["label"].toString()),
          "a dropped wire filters quick-add to compatible nodes");
    if (search()) search()->setText(preview.operation("output")["label"].toString());
    press(Qt::Key_Return);
    const auto outputs = nodesOf("output");
    const auto newOutput = outputs.isEmpty() ? QString() : outputs.first().toObject()["id"].toString();
    check(!newOutput.isEmpty() && stored()["edges"].toArray().contains(edge("cnt", "value", newOutput, "value")),
          "the node added from a dropped wire arrives connected");

    if (auto *add = visibleButton(*view, "Add node")) add->click();
    pump(50);
    bool picker = false;
    for (auto *dialog : QApplication::topLevelWidgets())
        picker |= dialog->isVisible() && dialog->accessibleName() == "Add node picker";
    check(!picker && menu() && menu()->isVisible(), "Add node opens quick-add; the modal node picker is gone");
    press(Qt::Key_Escape);
    preview.deleteBlueprint("quick-check");
}

void checkCanvasRun(BlueprintPreview &preview) {
    Theme::setDark(true);
    BlueprintPanel panel(&preview);
    openHome(panel, preview);
    panel.resize(1120, 720);
    panel.show();
    pump();
    const auto example = preview.example();
    const auto graphId = example["id"].toString();
    preview.saveBlueprint(example);
    preview.saveBlueprint(QJsonObject{{"id", "other-run-check"}, {"name", "Other blueprint"}, {"revision", 1},
                                      {"nodes", QJsonArray{preview.makeNode("input", "in", 0, 0)}}, {"edges", QJsonArray{}}});
    const auto open = [&](const QString &name) {
        if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
        pump();
        openFromLibrary(panel, name);
        pump(100);
    };
    open(example["name"].toString());
    auto *view = panel.findChild<BlueprintView *>();
    auto *bar = panel.findChild<BlueprintTopBar *>();
    const bool opened = view && bar && view->isVisible();
    check(opened, "the run check opens the example on the canvas");
    if (!opened) return;
    const auto statuses = [&] {
        QHash<QString, QString> result;
        for (auto *node : view->graphScene()->nodes()) result.insert(node->id(), node->runStatus());
        return result;
    };
    const auto anyStatus = [&](const QString &status) {
        const auto all = statuses();
        return std::any_of(all.cbegin(), all.cend(), [&](const QString &value) { return value == status; });
    };
    const auto latest = [&] { return preview.runs(graphId).first().toObject()["id"].toString(); };

    if (auto *run = visibleNamed<QPushButton>(*bar, "Run")) run->click();
    check(waitFor([&] { return anyStatus("running"); }) && bar->view() == BlueprintTopBar::View::Build,
          "Run starts from the Build view and shows the running node");
    const auto runId = preview.runs(graphId).isEmpty() ? QString() : latest();
    bool allPassed = waitForState(preview, runId, "passed");
    pump(50);
    for (const auto &step : preview.run(runId)["steps"].toArray())
        allPassed &= statuses().value(step.toObject()["id"].toString()) == "passed";
    check(!runId.isEmpty() && allPassed, "nodes step through to done");
    FloatingPanel *toast = nullptr;
    for (auto *panelWidget : view->findChildren<FloatingPanel *>())
        if (panelWidget->isVisible() && panelWidget->accessibleName() == "Run result") toast = panelWidget;
    auto *history = toast ? visibleButton(*toast, "Open in Run history") : nullptr;
    check(toast && history && visibleText(*toast, "Completed"), "a toast reports the result");
    if (history) history->click();
    pump(50);
    check(bar->view() == BlueprintTopBar::View::RunHistory && !toast->isVisible(), "the toast opens the run in Run history");
    if (auto *build = visibleButton(panel, "Build")) build->click();
    pump(50);

    bool chosen = false;
    QTimer::singleShot(0, &panel, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu) return;
        for (auto *action : menu->actions())
            if (action->data() == "failure") {
                chosen = true;
                menu->setActiveAction(action);
                QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QCoreApplication::sendEvent(menu, &enter);
                return;
            }
        menu->close();
    });
    if (auto *options = visibleNamed<QPushButton>(*bar, "Run options")) options->click();
    pump(50);
    check(chosen, "Run ▾ lists the test cases to run with");
    if (auto *run = visibleNamed<QPushButton>(*bar, "Run")) run->click();
    pump(50);
    const auto failureId = latest();
    QString failedNode;
    const bool failed = failureId != runId && waitForState(preview, failureId, "failed");
    pump(50);
    for (const auto &step : preview.run(failureId)["steps"].toArray())
        if (step.toObject()["status"] == "failed") failedNode = step.toObject()["id"].toString();
    check(failed && !failedNode.isEmpty() && statuses().value(failedNode) == "failed", "a failed step is marked on the canvas");

    // A run that needs an approval asks for it on the canvas, not only on the Run tab.
    bool approvalChosen = false;
    QTimer::singleShot(0, &panel, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu) return;
        for (auto *action : menu->actions())
            if (action->data() == "approval") {
                approvalChosen = true;
                menu->setActiveAction(action);
                QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QCoreApplication::sendEvent(menu, &enter);
                return;
            }
        menu->close();
    });
    if (auto *options = visibleNamed<QPushButton>(*bar, "Run options")) options->click();
    pump(50);
    if (auto *run = visibleNamed<QPushButton>(*bar, "Run")) run->click();
    const auto approvals = [&]() -> FloatingPanel * {
        for (auto *panelWidget : view->findChildren<FloatingPanel *>())
            if (panelWidget->isVisible() && panelWidget->objectName() == "blueprintCanvasApproval") return panelWidget;
        return nullptr;
    };
    const bool asked = approvalChosen && waitFor([&] { return approvals() && visibleButton(*approvals(), "Approve once"); });
    check(asked && bar->view() == BlueprintTopBar::View::Build,
          "a canvas run waiting for approval shows Approve once and Deny on the canvas");
    if (asked) {
        const auto approvalRun = latest();
        visibleButton(*approvals(), "Approve once")->click();
        check(waitForState(preview, approvalRun, "passed") && waitFor([&] { return !approvals(); }),
              "approving on the canvas finishes the run and closes the approval panel");
    }

    open("Other blueprint");
    check(view->graphScene()->node("in") && !anyStatus("passed") && !anyStatus("failed") && !anyStatus("running"),
          "run marks clear when another blueprint opens");
    preview.deleteBlueprint("other-run-check");
}

void checkDetails(BlueprintPreview &preview) {
    Theme::setDark(true);
    const auto docs = BlueprintDetails::docs();
    QStringList missing;
    for (const auto &value : preview.fixtures()["operations"].toArray()) {
        const auto spec = value.toObject();
        const auto id = spec["id"].toString();
        if (spec["legacyOnly"].toBool() || QStringList{"selector", "extractor", "lookup", "pricing"}.contains(id)) continue;
        if (docs[id].toObject()["about"].toString().isEmpty()) missing << id;
    }
    // The live catalog on dev adds these; the fixture preview cannot build it without a backend.
    for (const auto &id : {"generate", "reason", "constant", "build-object", "template", "compare", "choose",
                           "validate", "filter", "sort", "search", "read-files", "write-file", "run-blueprint",
                           "run-command", "open", "append-rows", "train-lora", "for-each", "branch", "merge", "pick", "summarize", "pluck", "split", "join",
                           "extract", "calculate", "merge-objects", "now"})
        if (docs[id].toObject()["about"].toString().isEmpty()) missing << id;
    check(missing.isEmpty(), "every library operation has an explanation");
    if (!missing.isEmpty()) fprintf(stderr, "[blueprint-editor] missing docs: %s\n", qPrintable(missing.join(", ")));

    BlueprintPanel panel(&preview);
    openHome(panel, preview);
    panel.resize(1120, 720);
    panel.show();
    pump();
    // A fresh copy of the example, so no earlier check's runs count as its last run.
    auto example = preview.example();
    example["id"] = "details-check";
    example["name"] = "Details check";
    const auto graphId = example["id"].toString();
    preview.saveBlueprint(example);
    if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
    pump();
    openFromLibrary(panel, example["name"].toString());
    pump(100);
    auto *view = panel.findChild<BlueprintView *>();
    auto *details = panel.findChild<BlueprintDetails *>();
    const auto nodes = example["nodes"].toArray();
    const bool opened = view && details && nodes.size() > 1 && view->graphScene()->node(nodes.at(1).toObject()["id"].toString());
    check(opened, "the details check opens the example");
    if (!opened) return;
    const auto first = nodes.at(0).toObject()["id"].toString();
    const auto second = nodes.at(1).toObject()["id"].toString();
    const auto select = [&](const QString &id) {
        view->fit();
        pump();
        click(view->viewport(), viewPoint(*view, view->graphScene()->node(id)->sceneBoundingRect().center()));
        pump(50);
    };
    const auto tab = [&](const char *name) {
        if (auto *button = visibleNamed<QPushButton>(*details, name)) button->click();
        pump();
    };
    select(first);
    key(view->viewport(), Qt::Key_I, {}, "i");
    pump(50);
    // Every node and tab gets the height its own text needs, up to the free canvas.
    {
        QSet<int> heights;
        bool fits = true;
        auto *scroll = details->findChild<QScrollArea *>("blueprintDetailsScroll");
        for (const auto &value : nodes) {
            const auto id = value.toObject()["id"].toString();
            details->hide();
            select(id);
            key(view->viewport(), Qt::Key_I, {}, "i");
            pump(50);
            for (const char *name : {"Inputs & outputs", "Last run", "Overview"}) {
                tab(name);
                heights.insert(details->height());
                const auto *page = scroll->widget()->layout();
                const auto open = view->openArea().adjusted(0, -FloatingPanel::shadowMargin(), 0, FloatingPanel::shadowMargin());
                const bool full = details->height() == open.height();
                fits &= (full || (scroll->verticalScrollBar()->maximum() == 0
                                          && scroll->viewport()->height() == page->totalHeightForWidth(scroll->viewport()->width())))
                    && open.top() <= details->y() && details->geometry().bottom() <= open.bottom();
            }
        }
        check(fits && heights.size() > 4, "the details window is as tall as the open tab of its node needs");
        details->hide();
        select(first);
        key(view->viewport(), Qt::Key_I, {}, "i");
        pump(50);
    }
    const auto about = docs[BlueprintPreview::operationId(nodes.at(0).toObject())].toObject()["about"].toString();
    check(details->isVisible() && !about.isEmpty() && visibleText(*details, about.left(30)),
          "i opens the details window for the selected node");
    FloatingPanel *inspector = nullptr, *library = nullptr;
    for (auto *panelWidget : view->findChildren<FloatingPanel *>()) {
        if (!panelWidget->isVisible()) continue;
        if (panelWidget->accessibleName() == "Node inspector") inspector = panelWidget;
        if (panelWidget->accessibleName() == "Node library") library = panelWidget;
    }
    const auto box = details->geometry().adjusted(FloatingPanel::shadowMargin(), FloatingPanel::shadowMargin(),
                                                  -FloatingPanel::shadowMargin(), -FloatingPanel::shadowMargin());
    const auto bodyOf = [](FloatingPanel *panelWidget) {
        return panelWidget->geometry().adjusted(FloatingPanel::shadowMargin(), FloatingPanel::shadowMargin(),
                                                -FloatingPanel::shadowMargin(), -FloatingPanel::shadowMargin());
    };
    check((!inspector || !box.intersects(bodyOf(inspector))) && (!library || !box.intersects(bodyOf(library)))
              && view->freeArea().adjusted(-FloatingPanel::shadowMargin(), -FloatingPanel::shadowMargin(),
                                           FloatingPanel::shadowMargin(), FloatingPanel::shadowMargin()).contains(details->geometry()),
          "the details window opens in the free canvas area");
    tab("Last run");
    check(visibleText(*details, "Not run yet"), "Last run says when the node has not run");

    select(second);
    if (auto *info = visibleNamed<QPushButton>(panel, "Node details")) info->click();
    pump(50);
    tab("Inputs & outputs");
    check(details->isVisible() && visibleText(*details, "Wired from " + nodes.at(0).toObject()["name"].toString()),
          "details show what each pin is wired to");

    if (auto *bar = panel.findChild<BlueprintTopBar *>())
        if (auto *run = visibleNamed<QPushButton>(*bar, "Run")) run->click();
    pump(50);
    const auto runs = preview.runs(graphId);
    check(!runs.isEmpty() && waitForState(preview, runs.first().toObject()["id"].toString(), "passed"), "the example runs");
    select(first);
    key(view->viewport(), Qt::Key_I, {}, "i");
    pump(50);
    tab("Last run");
    check(details->isVisible() && visibleText(*details, "Completed"), "Last run shows the latest step");

    details->showFor("unheard-op", {}, {}, {}, QRect(40, 40, 10, 10));
    pump();
    check(details->isVisible() && visibleText(*details, "No description"), "an operation without docs still shows details");
    key(details, Qt::Key_Escape);
    QShortcutEvent escape(QKeySequence(Qt::Key_Escape), 0);
    for (auto *shortcut : details->findChildren<QShortcut *>()) QCoreApplication::sendEvent(shortcut, &escape);
    pump();
    check(!details->isVisible(), "Esc closes the details window");
    preview.deleteBlueprint("details-check");
}

void checkPolish(BlueprintPreview &preview, const QString &captures) {
    auto example = preview.example();
    example["id"] = "polish-check";
    example["name"] = "Polish check";
    preview.saveBlueprint(example);
    const auto firstId = example["nodes"].toArray().at(0).toObject()["id"].toString();
    BlueprintPanel panel(&preview);
    openHome(panel, preview);
    panel.resize(1104, 720);
    panel.show();
    pump();
    const auto openGraph = [&] {
        if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
        pump();
        openFromLibrary(panel, "Polish check");
        pump(100);
    };
    openGraph();
    auto *view = panel.findChild<BlueprintView *>();
    auto *details = panel.findChild<BlueprintDetails *>();
    if (!view || !details || !view->graphScene()->node(firstId)) {
        check(false, "the polish check opens its graph");
        return;
    }
    const auto capture = [&](QWidget &widget, const QString &name) {
        if (captures.isEmpty()) return;
        QDir().mkpath(captures);
        check(widget.grab().save(QDir(captures).filePath(name + ".png")), "saved editor reference capture");
    };
    const auto select = [&](const QString &id) {
        click(view->viewport(), viewPoint(*view, view->graphScene()->node(id)->sceneBoundingRect().center()));
        pump(320);  // the inspector's slide-in
    };
    const auto openQuickAdd = [&] {
        QCursor::setPos(view->viewport()->mapToGlobal(view->freeArea().center()));
        key(view->viewport(), Qt::Key_Space, {}, " ");
        pump(50);
        return panel.findChild<BlueprintQuickAdd *>();
    };

    const int storedSize = QSettings().value("appearance/interfaceSize", 1).toInt();
    for (const bool dark : {true, false})
        for (const int size : {1, 2})
            for (const int width : {1104, 800}) {
                QSettings().setValue("appearance/interfaceSize", size);
                Theme::applyPreferences();
                Theme::setDark(dark);
                panel.resize(width, 720);
                pump(150);
                view->fit();
                select(firstId);
                QStringList found = TextFit::clippedText(view);
                const auto name = QString("%1/%2/%3").arg(dark ? "dark" : "light", size == 2 ? "Large" : "Default").arg(width);
                if (auto *menu = openQuickAdd()) {
                    found << TextFit::clippedText(menu);
                    if (size == 1 && width == 1104) capture(panel, QString("blueprints-quick-add-%1").arg(dark ? "dark" : "light"));
                    menu->dismiss();
                }
                key(view->viewport(), Qt::Key_I, {}, "i");
                pump(50);
                if (details->isVisible()) {
                    found << TextFit::clippedText(details);
                    if (size == 1 && width == 1104) capture(panel, QString("blueprints-details-%1").arg(dark ? "dark" : "light"));
                    details->hide();
                }
                if (size == 1) capture(panel, QString("blueprints-editor-%1%2").arg(dark ? "dark" : "light", width == 800 ? "-compact" : ""));
                found.removeDuplicates();
                check(found.isEmpty(), qPrintable(TextFit::describe(name, "Blueprints editor", found)));
            }
    QSettings().setValue("appearance/interfaceSize", storedSize);
    Theme::applyPreferences();
    Theme::setDark(true);
    panel.resize(1104, 720);
    pump(150);

    // The editor from the keyboard alone.
    view->fit();
    pump();
    QFocusEvent focusIn(QEvent::FocusIn, Qt::TabFocusReason);
    QCoreApplication::sendEvent(view, &focusIn);
    view->setFocus(Qt::TabFocusReason);
    bool keyboard = true;
    const auto step = [&](bool passed, const char *what) {
        if (!passed) fprintf(stderr, "[blueprint-editor] keyboard step failed: %s\n", what);
        keyboard &= passed;
    };
    const int nodesBefore = preview.blueprint("polish-check")["nodes"].toArray().size();
    auto *menu = openQuickAdd();
    step(menu && menu->isVisible(), "Space opens quick-add");
    if (auto *field = menu ? menu->findChild<QLineEdit *>() : nullptr) {
        field->setText("Count items");
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QCoreApplication::sendEvent(field, &enter);
        pump(50);
    }
    step(preview.blueprint("polish-check")["nodes"].toArray().size() == nodesBefore + 1, "Enter adds the node");
    QShortcutEvent slash(QKeySequence(Qt::Key_Slash), 0);
    for (auto *shortcut : panel.findChildren<QShortcut *>())
        if (shortcut->key() == QKeySequence(Qt::Key_Slash)) QCoreApplication::sendEvent(shortcut, &slash);
    pump();
    auto *search = visibleNamed<QLineEdit>(panel, "Search nodes");
    step(search && panel.window()->focusWidget() == search, "/ focuses the library search");
    view->setFocus(Qt::TabFocusReason);
    const auto before = view->centerInGraph();
    key(view->viewport(), Qt::Key_Right);
    pump();
    step(view->centerInGraph() != before, "arrows pan");
    int zoomed = -1;
    const auto watch = QObject::connect(view, &BlueprintView::zoomChanged, [&](int percent) { zoomed = percent; });
    key(view->viewport(), Qt::Key_F, {}, "f");
    pump();
    QObject::disconnect(watch);
    step(zoomed > 0, "F fits");
    view->setSelection(firstId);
    key(view->viewport(), Qt::Key_I, {}, "i");
    pump(50);
    step(details->isVisible(), "i opens details");
    QShortcutEvent escape(QKeySequence(Qt::Key_Escape), 0);
    for (auto *shortcut : details->findChildren<QShortcut *>()) QCoreApplication::sendEvent(shortcut, &escape);
    pump();
    step(!details->isVisible(), "Esc closes details");
    select(firstId);
    QSet<QWidget *> chain;
    for (QWidget *w = view->nextInFocusChain(); w && w != view && !chain.contains(w); w = w->nextInFocusChain()) chain.insert(w);
    const auto reachable = [&](QWidget *target) {
        return target && chain.contains(target) && (target->focusPolicy() & Qt::TabFocus);
    };
    step(reachable(visibleNamed<QLineEdit>(panel, "Name (optional)")) && reachable(visibleNamed<QPushButton>(panel, "Delete node")),
         "Tab reaches the inspector's fields and Delete node");
    check(keyboard, "every editor action works from the keyboard");

    // Dragging a node to the canvas edge keeps scrolling.
    view->fit();
    pump();
    const auto centre = view->centerInGraph();
    const auto from = viewPoint(*view, view->graphScene()->node(firstId)->sceneBoundingRect().center());
    drag(view->viewport(), from, QPointF(view->viewport()->width() - 4, from.y()), 250);
    pump();
    check(view->centerInGraph().x() > centre.x() + 20, "dragging a node to the edge scrolls the canvas");
    preview.deleteBlueprint("polish-check");
}

void checkReviewFixes(BlueprintPreview &preview) {
    Theme::setDark(true);
    // A port that takes a wire's type keeps a same-type operation's other port in step.
    const auto cnt = preview.makeNode("count", "cnt", 0, 0), out = preview.makeNode("output", "out", 320, 0);
    const auto connected = preview.connectGraph(QJsonObject{{"nodes", QJsonArray{cnt, out}}, {"edges", QJsonArray{}}},
                                                edge("cnt", "value", "out", "value"));
    QJsonObject retyped;
    for (const auto &value : connected["nodes"].toArray())
        if (value.toObject()["id"] == "out") retyped = value.toObject();
    check(retyped["in"].toArray().first().toObject()["type"] == "integer"
              && retyped["out"].toArray().first().toObject()["type"] == "integer",
          "a wire that retypes a same-type input retypes its output too");
    BlueprintNodeFields same(preview, "output", out);
    same.show();
    pump();
    auto *inputType = visibleNamed<QComboBox>(same, "Input port type");
    // Read the node the moment the edit is reported, as the inspector saves it.
    QJsonObject edited;
    QObject::connect(&same, &BlueprintNodeFields::edited, [&] { if (edited.isEmpty()) edited = same.node(); });
    if (inputType) inputType->setCurrentIndex(inputType->findData("object"));
    check(inputType && edited["in"].toArray().first().toObject()["type"] == "object"
              && edited["out"].toArray().first().toObject()["type"] == "object",
          "changing a same-type input in the fields changes its output too");

    // Editing a node the catalog doesn't know keeps what it is.
    auto odd = preview.makeNode("output", "odd", 0, 0);
    odd["kind"] = "unheard";
    odd["operation"] = "mystery-op";
    BlueprintNodeFields unknown(preview, "unheard", odd);
    unknown.show();
    pump();
    if (auto *name = visibleNamed<QLineEdit>(unknown, "Name (optional)")) name->setText("Renamed");
    const auto kept = unknown.node();
    check(kept["name"] == "Renamed" && kept["operation"] == "mystery-op" && kept["kind"] == "unheard"
              && kept["in"] == odd["in"] && kept["out"] == odd["out"],
          "renaming a node of an unknown kind keeps its kind, operation and ports");

    // Edits don't refit the camera once a graph is open.
    BlueprintPanel panel(&preview);
    openHome(panel, preview);
    panel.resize(1120, 720);
    panel.show();
    pump();
    auto example = preview.example();
    example["id"] = "refit-check";
    example["name"] = "Refit check";
    preview.saveBlueprint(example);
    if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
    pump();
    openFromLibrary(panel, "Refit check");
    pump(100);
    auto *view = panel.findChild<BlueprintView *>();
    const auto first = example["nodes"].toArray().at(0).toObject()["id"].toString();
    if (view && view->graphScene()->node(first)) {
        click(view->viewport(), viewPoint(*view, view->graphScene()->node(first)->sceneBoundingRect().center()));
        pump(50);
        const int zoom = view->zoomPercent();
        const auto centre = view->centerInGraph();
        if (auto *name = visibleNamed<QLineEdit>(panel, "Name (optional)")) {
            name->setText("Renamed message");
            name->setModified(true);
            emit name->editingFinished();
        }
        pump(50);
        check(view->zoomPercent() == zoom && view->centerInGraph() == centre, "saving an edit does not refit the camera");
    } else check(false, "the refit check opens its graph");
    preview.deleteBlueprint("refit-check");
}

// Files nodes: in the Tools group and quick-add, warn until their folder or path is wired,
// accept a dropped wire on Value, and keep several settings on one node.
void checkFilesNodes(const QString &captures) {
    BackendClient offline;
    BlueprintPreview live(offline, nullptr);
    QStringList tools;
    for (const auto &[group, entries] : BlueprintLibraryDock::groups(live, {}, {}))
        for (const auto &entry : entries)
            if (group == "tools") tools << entry.operation;
    check(tools.contains("read-files") && tools.contains("write-file"), "the Tools group lists Read files and Write a file");
    bool found = false;
    for (const auto &[group, entries] : BlueprintLibraryDock::groups(live, "read", {}))
        for (const auto &entry : entries) found |= entry.operation == "read-files";
    check(found, "quick-add search for \"read\" finds Read files");
    check(BlueprintStyle::nodeFamily("files") == "tools" && BlueprintStyle::nodeIcon("files") == "folder",
          "Files nodes use the Tools family colour and a folder icon");

    const auto read = live.makeNode("read-files", "read", 0, 0);
    check(read["pattern"] == "*" && read["max_files"] == "200" && read["in"].toArray().first().toObject()["id"] == "folder",
          "a new Read files node starts with pattern * and a 200-file limit");
    const QJsonObject lone{{"id", "files"}, {"nodes", QJsonArray{read}}, {"edges", QJsonArray{}}};
    check(live.issues(lone).join("\n").contains("needs a connection to Folder"),
          "a new Read files node counts as an issue until its folder is connected");
    auto bad = read;
    bad["max_files"] = "5000";
    check(!live.settingError(bad).isEmpty() && live.settingError(read).isEmpty(), "the file limit must be 1 to 1000");

    const auto write = live.makeNode("write-file", "write", 200, 0);
    const auto text = live.makeNode("constant", "text", -200, 0);
    check(write["format"] == "text" && write["overwrite"] == "no" && write["in"].toArray().first().toObject()["id"] == "value",
          "a new Write a file node writes text, never overwrites, and takes its value first");
    const QJsonObject pair{{"id", "files"}, {"nodes", QJsonArray{text, write}}, {"edges", QJsonArray{}}};
    check(live.dropError(pair, QJsonObject{{"from", "text"}, {"out", "value"}, {"to", "write"}, {"in", "value"}}).isEmpty(),
          "a dropped text wire connects to Write a file's Value");
    const auto docs = BlueprintDetails::docs();
    check(!docs["read-files"].toObject()["ports"].toObject()["in.folder"].toString().isEmpty()
              && !docs["write-file"].toObject()["ports"].toObject()["in.path"].toString().isEmpty(),
          "the details window explains each Files port, since the inspector shows no port notes");

    BlueprintNodeFields fields(live, "files", write);
    auto *format = fields.findChild<QComboBox *>("Format");
    auto *overwrite = fields.findChild<QComboBox *>("Overwrite");
    check(format && overwrite && overwrite->findData("both") >= 0 && overwrite->currentData() == "no",
          "Write a file shows Format and Overwrite settings, with Keep both, and never replaces by default");
    if (format && overwrite) {
        int edits = 0;
        QObject::connect(&fields, &BlueprintNodeFields::edited, [&] { ++edits; });
        format->setCurrentIndex(format->findData("csv"));
        overwrite->setCurrentIndex(overwrite->findData("yes"));
        const auto edited = fields.node();
        check(edits == 2 && edited["format"] == "csv" && edited["overwrite"] == "yes",
              "each Files setting edit is reported and kept on the node");
    }
    if (!captures.isEmpty()) {
        QDir().mkpath(captures);
        for (const bool dark : {true, false}) {
            Theme::setDark(dark);
            for (const auto &node : {read, write}) {
                FloatingPanel host;
                host.setFixedSize(BlueprintInspector::panelWidth + 2 * FloatingPanel::shadowMargin(), 1000);
                auto *layout = new QVBoxLayout(&host);
                auto *inspector = new BlueprintInspector(live);
                layout->addWidget(inspector);
                inspector->setNode(QJsonObject{{"id", "f"}, {"nodes", QJsonArray{node}}, {"edges", QJsonArray{}}},
                                   node["id"].toString());
                host.show();
                pump(60);
                host.grab().save(QDir(captures).filePath(QString("blueprints-%1-inspector-%2.png")
                    .arg(node["operation"].toString(), dark ? "dark" : "light")));
            }
        }
        Theme::setDark(true);
    }
}

// Workflow nodes: their own family, a warning until a blueprint is chosen, ports derived from the
// child, an array wire that only For each accepts, and progress on the node while it runs.
void checkWorkflowNodes() {
    BackendClient offline;
    BlueprintPreview live(offline, nullptr);
    QStringList workflows;
    for (const auto &[group, entries] : BlueprintLibraryDock::groups(live, {}, {}))
        for (const auto &entry : entries)
            if (group == "workflows") workflows << entry.operation;
    check(workflows.contains("run-blueprint") && workflows.contains("for-each"),
          "the Workflows group lists Run a blueprint and For each item");
    check(BlueprintStyle::families().contains("workflows") && BlueprintStyle::familyLabel("workflows") == "Workflows"
              && BlueprintStyle::familyColor("workflows") == QColor(Theme::blueprintFamilyWorkflows()),
          "Workflow nodes have their own family, label and colour token");

    const auto run = live.makeNode("run-blueprint", "run", 0, 0);
    const QJsonObject lone{{"id", "wf"}, {"nodes", QJsonArray{run}}, {"edges", QJsonArray{}}};
    check(run["in"].toArray().isEmpty() && live.issues(lone).join("\n").contains("needs a blueprint to run"),
          "a new Run a blueprint node has no pins and counts as an issue until a blueprint is chosen");

    // A child revision as the editor loads it: Input "item" (text) → … → Output "label" (text).
    const auto textPort = [](const QString &id) {
        return QJsonObject{{"id", id}, {"name", "Value"}, {"type", "text"}, {"schema", QJsonObject{{"type", "string"}}}};
    };
    const QJsonObject child{{"nodes", QJsonArray{
        QJsonObject{{"id", "item"}, {"name", "Item"}, {"kind", "input"}, {"out", QJsonArray{textPort("value")}}},
        QJsonObject{{"id", "label"}, {"name", "Label"}, {"kind", "output"}, {"in", QJsonArray{textPort("value")}},
                    {"out", QJsonArray{textPort("value")}}}}}};
    const auto [runIn, runOut] = BlueprintPreview::childPorts(child, "run-blueprint", {});
    check(runIn.size() == 1 && runIn.first().toObject()["id"] == "item" && runIn.first().toObject()["type"] == "text"
              && runOut.size() == 1 && runOut.first().toObject()["id"] == "label",
          "Run a blueprint takes one pin per child Input and Output, with the child's types");
    const auto [eachIn, eachOut] = BlueprintPreview::childPorts(child, "for-each", "item");
    check(eachIn.size() == 1 && eachIn.first().toObject()["id"] == "items"
              && eachIn.first().toObject()["schema"].toObject()["items"].toObject()["type"] == "string"
              && eachOut.size() == 2 && eachOut.at(0).toObject()["id"] == "results" && eachOut.at(1).toObject()["id"] == "errors",
          "For each takes a list of the item Input's type and returns results and errors");
    check(BlueprintPreview::childPorts(child, "for-each", "missing").first.isEmpty(),
          "For each needs an item Input the child has");

    const auto rows = live.makeNode("dataset-rows", "rows", -200, 0);
    const auto each = live.makeNode("for-each", "each", 0, 0);
    const QJsonObject pair{{"id", "wf"}, {"nodes", QJsonArray{rows, each, run}}, {"edges", QJsonArray{}}};
    check(live.dropError(pair, QJsonObject{{"from", "rows"}, {"out", "rows"}, {"to", "each"}, {"in", "items"}}).isEmpty()
              && each["max_items"] == "200" && each["on_error"] == "stop",
          "an array wire connects to For each item's Items; it starts with a 200-item limit and stops on failure");

    auto pinned = run;
    pinned["blueprint"] = "child";
    pinned["revision"] = 3;
    pinned["blueprintName"] = "Label item";
    pinned["in"] = runIn;
    pinned["out"] = runOut;
    BlueprintScene scene(live);
    scene.setGraph(QJsonObject{{"id", "wf"}, {"nodes", QJsonArray{pinned}}, {"edges", QJsonArray{}}});
    auto *item = scene.node("run");
    check(item && item->pin(false, "item") && item->pin(true, "label"), "a picked child's pins appear on the node");
    if (item) {
        item->setRunStatus("running");
        item->setProgress("12 / 200");
        check(item->progress() == "12 / 200", "a running For each shows its progress on the node");
    }
}

// Branch, Merge and On failure: their own Flow family, paths that follow the value's type, a Failed pin
// that comes and goes with "Take the failure path", and skipped steps drawn muted.
void checkFlowNodes() {
    BackendClient offline;
    BlueprintPreview live(offline, nullptr);
    QStringList flow;
    for (const auto &[group, entries] : BlueprintLibraryDock::groups(live, {}, {}))
        for (const auto &entry : entries)
            if (group == "flow") flow << entry.operation;
    check(flow.contains("branch") && flow.contains("merge") && BlueprintStyle::familyLabel("flow") == "Flow"
              && BlueprintStyle::familyColor("flow") == QColor(Theme::blueprintFamilyFlow()),
          "the Flow group lists Branch and Merge with their own colour token");

    const auto branch = live.makeNode("branch", "split", 0, 0);
    QStringList ports;
    for (const auto &side : {"in", "out"})
        for (const auto &port : branch[side].toArray()) ports << port.toObject()["id"].toString();
    check(ports == QStringList({"condition", "value", "true", "false"}), "a new Branch has condition and value, true and false");
    const auto typed = live.withPortType(branch, "in", "value", "integer");
    bool follow = true;
    for (const auto &port : typed["out"].toArray()) follow &= port.toObject()["type"] == "integer";
    check(follow, "Branch paths take the type of the value wired in");
    const auto merge = live.makeNode("merge", "join", 0, 0);
    const auto mergeTyped = live.withPortType(merge, "in", "a", "object");
    check(mergeTyped["in"].toArray().at(1).toObject()["type"] == "object" && mergeTyped["out"].toArray().first().toObject()["type"] == "object",
          "Merge inputs and output share one type");

    const auto ask = live.makeNode("generate", "ask", 0, 0);
    BlueprintNodeFields fields(live, "model", ask);
    auto *onFailure = fields.findChild<QComboBox *>("If this step fails");
    auto *retries = fields.findChild<QComboBox *>("Retries");
    check(onFailure && retries && retries->count() == 4, "Model steps offer If this step fails and 0 to 3 retries");
    if (onFailure && retries) {
        onFailure->setCurrentIndex(onFailure->findData("fallback"));
        retries->setCurrentIndex(retries->findData("2"));
        const auto edited = fields.node();
        const auto out = edited["out"].toArray();
        check(edited["onFailure"] == "fallback" && edited["retries"] == "2" && out.last().toObject()["id"] == "failed"
                  && fields.portsChanged(),
              "Take the failure path adds a Failed pin");
        onFailure->setCurrentIndex(onFailure->findData("stop"));
        const auto back = fields.node()["out"].toArray();
        check(std::none_of(back.cbegin(), back.cend(), [](const auto &port) { return port.toObject()["id"] == "failed"; }),
              "Stop removes the Failed pin");
    }
    BlueprintNodeFields templateFields(live, "transform", live.makeNode("template", "fill", 0, 0));
    check(templateFields.findChild<QComboBox *>("If this step fails") && !templateFields.findChild<QComboBox *>("Retries"),
          "other steps offer the failure path but no retries");
    BlueprintNodeFields branchFields(live, "flow", branch);
    check(!branchFields.findChild<QComboBox *>("If this step fails"), "Branch has no On failure setting");

    BlueprintScene scene(live);
    scene.setGraph(QJsonObject{{"id", "flow"}, {"nodes", QJsonArray{branch}}, {"edges", QJsonArray{}}});
    if (auto *item = scene.node("split")) {
        item->setRunStatus("skipped");
        check(item->runStatus() == "skipped", "a skipped step keeps its skipped state on the canvas");
    }
}

// Data helpers and wired settings: the Transform group's new operations replace Get first item and
// Count items, and a wireable setting's switch adds and removes its input pin.
void checkDataHelpers() {
    BackendClient offline;
    BlueprintPreview live(offline, nullptr);
    QStringList transform;
    for (const auto &[group, entries] : BlueprintLibraryDock::groups(live, {}, {}))
        for (const auto &entry : entries)
            if (group == "transform") transform << entry.operation;
    const QStringList added{"pick", "summarize", "pluck", "split", "join", "extract", "calculate", "merge-objects", "now"};
    check(std::all_of(added.cbegin(), added.cend(), [&](const QString &op) { return transform.contains(op); })
              && !transform.contains("first") && !transform.contains("count"),
          "the Transform group lists the data helpers and no longer Get first item or Count items");
    auto field = live.makeNode("field", "get", 0, 0);
    check(field["path"] == "name" && live.operation("field")["label"] == "Get field" && live.settingError(field).isEmpty(),
          "a new Get field reads a path and passes the setting check");
    field["path"] = R"(rows[0]["First Name"])";
    const bool quoted = live.settingError(field).isEmpty();
    field["path"] = "a..b";
    check(quoted && !live.settingError(field).isEmpty(), "Get field accepts quoted keys and indexes and rejects empty parts");
    auto rules = live.makeNode("filter", "keep", 0, 0);
    rules["setting"] = "queue = \"billing\"\nitems[0].price > 3";
    const bool twoRules = live.settingError(rules).isEmpty();
    rules["setting"] = "queue = \"billing\"\nnot a rule";
    check(twoRules && live.settingError(rules).contains("not a rule"), "Filter rows checks each of several rule lines");

    // Phase 4: Run command and Open replace Request approval in the Tools group.
    QStringList tools;
    for (const auto &[group, entries] : BlueprintLibraryDock::groups(live, {}, {}))
        for (const auto &entry : entries)
            if (group == "tools") tools << entry.operation;
    check(tools.contains("run-command") && tools.contains("open") && !tools.contains("approval"),
          "the Tools group lists Run command and Open, and no longer Request approval");
    check(BlueprintPreview::commandWords(R"(notify.sh "{name} done" a\ b 'x y')")
              == QStringList{"notify.sh", "{name} done", "a b", "x y"}
              && BlueprintPreview::commandWords("notify.sh 'open").isEmpty(),
          "command words split like the backend: quotes group words, unmatched quotes fail");
    auto command = live.makeNode("run-command", "notify", 0, 0);
    const bool commandOk = live.settingError(command).isEmpty();
    const auto commandError = [&](const QString &text) {
        auto copy = command;
        copy["command"] = text;
        return live.settingError(copy);
    };
    check(commandOk && commandError("{path} x").contains("program")
              && commandError("notify.sh {path} {other}").contains("other")
              && commandError("notify.sh").contains("{path}")
              && commandError("notify.sh '{path}").contains("quote")
              && commandError(R"(sh -c "echo {path}")").contains("runs its arguments")
              && commandError("cmd.exe /c type {path}").contains("runs its arguments")
              && commandError(QString::fromUtf8("notify.sh\u00a0{path}")).contains("program")
              && commandError(R"("" {path})").contains("program to run"),
          "Run command checks the program word, every field's port, unused ports and quotes");
    command["timeout_s"] = "601";
    check(live.settingError(command).contains("600"), "Run command's time limit is 1 to 600 seconds");

    // Phase 5: Save to dataset in Sources, Train adapter in Models, and file and folder Inputs.
    QStringList sources, models;
    for (const auto &[group, entries] : BlueprintLibraryDock::groups(live, {}, {}))
        for (const auto &entry : entries) {
            if (group == "sources") sources << entry.operation;
            if (group == "models") models << entry.operation;
        }
    check(sources.contains("append-rows") && models.contains("train-lora")
              && BlueprintStyle::nodeIcon("training") == "graduation-cap",
          "the library lists Save to dataset under Sources and Train adapter under Models");
    auto train = live.makeNode("train-lora", "train", 0, 0);
    const bool trainOk = live.settingError(train).isEmpty();
    train["epochs"] = "0";
    const bool epochs = live.settingError(train).contains("epochs");
    train["epochs"] = "3";
    train["learning_rate"] = "2";
    check(trainOk && epochs && live.settingError(train).contains("learning rate"),
          "Train adapter checks its epochs and learning rate");
    auto saveRows = live.makeNode("append-rows", "save", 0, 0);
    const bool saveOk = live.settingError(saveRows).isEmpty();
    saveRows["dataset_name"] = " ";
    check(saveOk && live.settingError(saveRows).contains("Name"), "Save to dataset needs a dataset name");
    auto folder = live.makeNode("input", "folder", 0, 0);
    folder["input_type"] = "folder";
    auto out = folder["out"].toArray().first().toObject();
    out["type"] = "object";
    folder["out"] = QJsonArray{out};
    check(live.settingError(folder).contains("Text"), "a folder Input must pass text");
    BlueprintNodeFields fields(live, "files", live.makeNode("read-files", "read", 0, 0));
    auto *wire = fields.findChild<QCheckBox *>("pattern wire");
    check(wire && !wire->isChecked(), "Read files' Pattern offers Take from a wire");
    if (wire) {
        const auto hasPin = [&] {
            const auto in = fields.node()["in"].toArray();
            return std::any_of(in.cbegin(), in.cend(), [](const auto &port) { return port.toObject()["id"] == "pattern"; });
        };
        wire->setChecked(true);
        const bool added = hasPin() && fields.portsChanged();
        wire->setChecked(false);
        check(added && !hasPin(), "Take from a wire adds a Pattern pin, and turning it off removes it");
    }
}

// Model, Reasoning and LoRA settings at both interface sizes, in fixture and live mode (the live
// fields only appear with a backend, so a client that never connects stands in for one).
void checkModelInspectorFit(BlueprintPreview &fixture, const QString &captures) {
    BackendClient offline;
    BlueprintPreview live(offline, nullptr);
    const int storedSize = QSettings().value("appearance/interfaceSize", 1).toInt();
    for (auto *preview : {&fixture, &live}) {
        for (const QString operation : {"generate", "reason", "lora", "build-object", "read-files", "write-file",
                                        "run-command", "open", "append-rows", "train-lora", "run-blueprint", "for-each", "summarize", "split", "extract", "now"}) {
            auto node = preview->makeNode(operation, "m", 0, 0);
            const QJsonObject graph{{"id", "fit"}, {"nodes", QJsonArray{node}}, {"edges", QJsonArray{}}};
            for (const int size : {1, 2}) {
                QSettings().setValue("appearance/interfaceSize", size);
                Theme::applyPreferences();
                FloatingPanel host;
                host.setFixedSize(BlueprintInspector::panelWidth + 2 * FloatingPanel::shadowMargin(), 1300);
                auto *layout = new QVBoxLayout(&host);
                auto *scroll = new QScrollArea;
                scroll->setWidgetResizable(true);
                scroll->setFrameShape(QFrame::NoFrame);
                scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
                auto *inspector = new BlueprintInspector(*preview);
                scroll->setWidget(inspector);
                layout->addWidget(scroll);
                inspector->setNode(graph, "m");
                host.show();
                pump(80);
                QStringList found = TextFit::clippedText(&host);
                found.removeDuplicates();
                const auto name = QString("%1/%2/%3").arg(preview->live() ? "live" : "fixture", operation,
                                                           size == 2 ? "Large" : "Default");
                check(found.isEmpty() && inspector->width() <= scroll->viewport()->width(),
                      qPrintable(TextFit::describe(name, "Model inspector", found)));
                if (!captures.isEmpty() && size == 1 && preview->live() && operation == "generate") {
                    QDir().mkpath(captures);
                    host.grab().save(QDir(captures).filePath("blueprints-model-inspector-dark.png"));
                }
            }
        }
    }
    QSettings().setValue("appearance/interfaceSize", storedSize);
    Theme::applyPreferences();
    Theme::setDark(true);
}

// The project launcher: every project as a row with My workflows first, a detail pane for the selection, a
// Locate button for a missing folder, Enter to open, and long names and paths elided rather than cut.
void checkLauncher(BlueprintPreview &preview, const QString &captures) {
    const bool original = Theme::isDark();
    preview.setCurrentProject({});
    auto sorter = preview.example();
    sorter["id"] = "launcher-sorter";
    sorter["name"] = "Sort invoices";
    sorter["project_id"] = "fixture-invoices";
    preview.saveBlueprint(sorter);
    BlueprintPanel panel(&preview);
    panel.resize(1120, 720);
    panel.show();
    pump(60);
    auto *launcher = panel.findChild<QWidget *>("projectLauncher");
    auto *list = panel.findChild<QTreeWidget *>("projectList");
    auto *detail = panel.findChild<QWidget *>("projectDetail");
    check(launcher && launcher->isVisible() && list && detail, "Blueprints opens on the project launcher");
    if (!launcher || !list || !detail) return;
    for (const QString name : {"projectTabs", "projectFilter", "projectOpenFolder", "projectNew"}) {
        auto *widget = launcher->findChild<QWidget *>(name);
        check(widget && widget->isVisible(), qUtf8Printable("the launcher header shows " + name));
    }
    QStringList names;
    for (int i = 0; i < list->topLevelItemCount(); ++i) names << list->topLevelItem(i)->data(0, Qt::AccessibleTextRole).toString();
    check(names.size() == 4 && names.first() == "My workflows" && names.contains("Examples") && names.contains("Invoice sorter")
              && names.contains("Quarterly reports"),
          qUtf8Printable("the launcher lists the fixture projects with My workflows first: " + names.join(", ")));
    const auto row = [&](const QString &name) -> QTreeWidgetItem * {
        for (int i = 0; i < list->topLevelItemCount(); ++i)
            if (list->topLevelItem(i)->data(0, Qt::AccessibleTextRole).toString() == name) return list->topLevelItem(i);
        return nullptr;
    };
    const auto named = [&](const char *name) -> HubElideLabel * {
        for (auto *label : detail->findChildren<QLabel *>(name))
            if (label->isVisible()) return dynamic_cast<HubElideLabel *>(label);
        return nullptr;
    };
    const auto statValue = [&](int index) {
        const auto values = detail->findChildren<QLabel *>("projectStatValue");
        return index < values.size() ? values[index]->text() : QString();
    };
    auto *open = detail->findChild<QPushButton *>("projectOpen");
    auto *locate = detail->findChild<QPushButton *>("projectLocate");
    auto *reveal = detail->findChild<QPushButton *>("projectReveal");

    list->setCurrentItem(row("Invoice sorter"));
    pump(60);
    auto *detailName = named("projectDetailName");
    auto *detailFolder = named("projectFolder");
    check(detailName && detailName->fullText() == "Invoice sorter" && detailFolder
              && detailFolder->fullText() == "~/Magnite/projects/invoice-sorter" && statValue(0) == "1",
          "selecting a row fills the detail pane with its name, folder and workflow count");
    check(open && open->isVisible() && reveal && reveal->isVisible() && locate && !locate->isVisible(),
          "a project with its folder shows Open project and Show in folder");

    list->setCurrentItem(row("Quarterly reports"));
    pump(60);
    auto *missingRow = row("Quarterly reports");
    auto *missingCell = missingRow ? list->itemWidget(missingRow, 0) : nullptr;
    auto *missingPath = missingCell ? dynamic_cast<HubElideLabel *>(missingCell->findChild<QLabel *>("projectFolderMissing")) : nullptr;
    check(missingPath && missingPath->fullText().startsWith("Folder missing · "), "a row whose folder is gone says Folder missing");
    check(locate && locate->isVisible() && open && !open->isVisible() && visibleText(*detail, "Folder missing"),
          "the missing-folder project shows Locate… and no Open project");

    if (!captures.isEmpty()) {
        QDir().mkpath(captures);
        for (const bool dark : {true, false}) {
            Theme::setDark(dark);
            list->setCurrentItem(row("Invoice sorter"));
            pump(120);
            panel.grab().save(QDir(captures).filePath(QString("blueprints-projects-%1.png").arg(dark ? "dark" : "light")));
        }
        Theme::setDark(original);
    }

    // Long names and folders elide with the whole text in a tooltip; nothing is cut at an edge.
    const QString longName = "Quarterly vendor invoice reconciliation for the regional finance and procurement teams";
    const QString longFolder = QDir::homePath() + "/Magnite/projects/quarterly-vendor-invoice-reconciliation-for-the-"
                               "regional-finance-and-procurement-teams";
    QString longId;
    preview.createProject({{"name", longName}, {"folder", longFolder}, {"tint", "green"}},
                          [&](const QJsonObject &made, const QString &) { longId = made["id"].toString(); });
    pump(60);
    auto *longRow = row(longName);
    list->setCurrentItem(longRow);
    pump(80);
    auto *longCell = longRow ? list->itemWidget(longRow, 0) : nullptr;
    auto *rowName = longCell ? dynamic_cast<HubElideLabel *>(longCell->findChild<QLabel *>("projectName")) : nullptr;
    auto *rowFolder = longCell ? dynamic_cast<HubElideLabel *>(longCell->findChild<QLabel *>("projectFolder")) : nullptr;
    detailName = named("projectDetailName");
    detailFolder = named("projectFolder");
    const auto elided = [](HubElideLabel *label) {
        return label && label->text().endsWith(QChar(0x2026)) && label->toolTip().contains(label->fullText());
    };
    check(elided(rowName) && elided(rowFolder) && elided(detailName) && elided(detailFolder),
          "a long project name and folder elide in the row and the detail pane, whole in the tooltip");
    for (const int size : {1, 2}) {
        QSettings().setValue("appearance/interfaceSize", size);
        Theme::applyPreferences();
        pump(80);
        check(TextFit::clippedText(launcher).isEmpty(), qUtf8Printable(TextFit::describe(TextFit::sizeName(size), "project launcher",
                                                                                         TextFit::clippedText(launcher))));
    }
    QSettings().setValue("appearance/interfaceSize", 1);
    Theme::applyPreferences();
    if (!longId.isEmpty()) preview.deleteProject(longId, [](const QJsonObject &, const QString &) {});
    pump(60);

    // Enter on a selected row opens that project's workflows.
    list->setCurrentItem(row("Invoice sorter"));
    list->setFocus();
    pump(30);
    key(list, Qt::Key_Return);
    pump(60);
    QPushButton *back = nullptr;
    for (auto *button : panel.findChildren<QPushButton *>("projectBack")) if (button->isVisible()) back = button;
    check(preview.currentProject() == "fixture-invoices" && !launcher->isVisible() && back && back->isVisible()
              && visibleText(panel, "Invoice sorter"),
          "Enter opens the selected project");
    if (back) back->click();
    pump(60);
    check(launcher->isVisible() && list->currentItem() && list->currentItem()->data(0, Qt::AccessibleTextRole) == "Invoice sorter",
          "Back to projects returns to the launcher with the project still selected");
    preview.setCurrentProject({});
    preview.deleteBlueprint("launcher-sorter");
}

// New project: the folder follows the name's slug until edited, Create waits for a name, a refused name is
// explained under the name field, a template chosen on the Templates tab is preselected, and Create opens it.
void checkNewProject(BlueprintPreview &preview, const QString &captures) {
    const bool original = Theme::isDark();
    preview.setCurrentProject({});
    BlueprintPanel panel(&preview);
    panel.resize(1120, 720);
    panel.show();
    pump(60);
    const auto dialog = [&]() -> BlueprintNewProjectDialog * {
        for (auto *found : panel.findChildren<BlueprintNewProjectDialog *>("blueprintNewProject"))
            if (found->isVisible()) return found;
        return nullptr;
    };
    if (auto *create = panel.findChild<QPushButton *>("projectNew")) create->click();
    pump(60);
    auto *form = dialog();
    check(form != nullptr, "New project opens the New project dialog");
    if (!form) return;
    auto *name = form->findChild<QLineEdit *>("projectNameField");
    auto *folder = form->findChild<QLineEdit *>("projectFolderField");
    auto *description = form->findChild<QPlainTextEdit *>("projectDescriptionField");
    auto *templates = form->findChild<QComboBox *>("projectTemplate");
    auto *submit = form->findChild<QPushButton *>("projectCreate");
    auto *nameError = form->findChild<QLabel *>("projectNameError");
    check(name && folder && description && templates && submit && nameError && form->findChild<QPushButton *>("projectBrowse"),
          "the dialog has name, description, folder with Browse…, template and Create");
    if (!name || !folder || !description || !templates || !submit || !nameError) return;
    QStringList tints;
    for (auto *swatch : form->findChildren<QAbstractButton *>("projectTint")) tints << swatch->property("tint").toString();
    check(tints == QStringList{"orange", "purple", "blue", "green", "amber", "slate"}, qUtf8Printable("the dialog offers the six tints: " + tints.join(", ")));
    check(!submit->isEnabled(), "Create waits for a name");
    name->setText("Quarterly reports 2027");
    pump();
    check(folder->text() == "~/Magnite/projects/quarterly-reports-2027" && submit->isEnabled(),
          qUtf8Printable("the folder follows the name's slug and Create is enabled: " + folder->text()));
    check(name->maxLength() == 80, "a project name holds at most 80 characters");
    QStringList choices;
    for (int i = 0; i < templates->count(); ++i) choices << templates->itemText(i);
    check(choices.size() == 5 && choices.first() == "None" && choices.at(1) == "Ask my documents" && templates->currentIndex() == 0,
          qUtf8Printable("the template list is None, Ask my documents and the three examples, None chosen: " + choices.join(", ")));
    check(DialogChrome::problem(form, form->findChild<QLabel *>("hubDialogTitle"), submit).isEmpty(),
          qUtf8Printable("the New project dialog has the small title and both dividers: "
                         + DialogChrome::problem(form, form->findChild<QLabel *>("hubDialogTitle"), submit)));
    check(TextFit::clippedText(form).isEmpty(), qUtf8Printable(TextFit::describe("Default", "New project", TextFit::clippedText(form))));

    name->setText("Invoice sorter");
    pump();
    submit->click();
    pump(60);
    const int nameBottom = name->mapTo(form, QPoint(0, name->height())).y();
    const int errorTop = nameError->mapTo(form, QPoint(0, 0)).y();
    check(dialog() == form && nameError->isVisible() && nameError->text() == "A project with that name exists"
              && errorTop >= nameBottom && errorTop < description->mapTo(form, QPoint(0, 0)).y(),
          "a name already taken is explained under the name field and the dialog stays open");
    name->setText("Invoice sorter 2");
    pump();
    check(!nameError->isVisible(), "changing the name clears its error");

    folder->setText("~/Work/reports");
    folder->setModified(true);
    emit folder->textEdited(folder->text());
    name->setText("Weekly report");
    pump();
    check(folder->text() == "~/Work/reports", "a folder typed by hand stays when the name changes");
    description->setPlainText("Summarizes the week's tickets.");
    for (auto *swatch : form->findChildren<QAbstractButton *>("projectTint"))
        if (swatch->property("tint") == "green") swatch->click();
    check(form->body() == QJsonObject{{"name", "Weekly report"}, {"description", "Summarizes the week's tickets."},
                                      {"tint", "green"}, {"folder", QDir::homePath() + "/Work/reports"}},
          "Create sends the name, description, tint and folder with ~ expanded");
    if (!captures.isEmpty()) {
        QDir().mkpath(captures);
        for (const bool dark : {true, false}) {
            Theme::setDark(dark);
            pump(80);
            form->grab().save(QDir(captures).filePath(QString("blueprints-new-project-%1.png").arg(dark ? "dark" : "light")));
        }
        Theme::setDark(original);
    }
    submit->click();
    pump(80);
    QString madeId;
    for (const auto &value : preview.projects())
        if (value.toObject()["name"] == "Weekly report") madeId = value.toObject()["id"].toString();
    const auto made = preview.project(madeId);
    check(!dialog() && made["tint"] == "green" && made["description"] == "Summarizes the week's tickets."
              && made["folder"] == QDir::homePath() + "/Work/reports",
          "Create makes the project and closes the dialog");
    QPushButton *back = nullptr;
    for (auto *button : panel.findChildren<QPushButton *>("projectBack")) if (button->isVisible()) back = button;
    check(!madeId.isEmpty() && preview.currentProject() == madeId && back && back->isVisible(), "the new project opens");

    if (back) back->click();
    pump(60);
    if (auto *tabs = panel.findChild<QTabBar *>("projectTabs")) tabs->setCurrentIndex(1);
    pump(60);
    QPushButton *fromB = nullptr;
    for (auto *button : panel.findChildren<QPushButton *>("projectFromTemplate"))
        if (button->isVisible() && button->accessibleName() == "New project from Literature table") fromB = button;
    if (fromB) fromB->click();
    pump(60);
    form = dialog();
    auto *chosen = form ? form->findChild<QComboBox *>("projectTemplate") : nullptr;
    check(chosen && chosen->currentData().toString() == "b", "New project from this preselects that template");
    if (auto *field = form ? form->findChild<QLineEdit *>("projectNameField") : nullptr) field->setText("Papers");
    check(form && form->body()["template"] == "b", "Create sends the chosen template");
    if (form) form->reject();
    pump(30);
    if (!madeId.isEmpty()) preview.deleteProject(madeId, [](const QJsonObject &, const QString &) {});
    preview.setCurrentProject({});
    pump(30);
}

// The open project: a breadcrumb and workflow tabs over the editor, the explorer beside it listing only this
// project's workflows, Projects back to the launcher, and a workflow moved away leaving the explorer.
void checkOpenProject(BlueprintPreview &preview, const QString &captures) {
    const bool original = Theme::isDark();
    preview.setCurrentProject("fixture-invoices");
    auto sorter = preview.example();
    const auto sorterId = BlueprintPreview::id();
    sorter["id"] = sorterId;
    sorter["name"] = "Sort invoices";
    preview.saveBlueprint(sorter);
    const auto renameId = BlueprintPreview::id();
    preview.saveBlueprint(QJsonObject{{"id", renameId}, {"revision", 1}, {"name", "Rename files"},
                                      {"nodes", QJsonArray{}}, {"edges", QJsonArray{}}});
    preview.setCurrentProject({});
    BlueprintPanel panel(&preview);
    panel.resize(1280, 800);
    panel.show();
    pump(60);
    panel.openProject("fixture-invoices");
    pump(60);
    panel.openBlueprint(sorterId);
    pump(120);
    auto *explorer = panel.findChild<BlueprintExplorer *>("projectExplorer");
    auto *crumb = panel.findChild<QPushButton *>("projectCrumb");
    auto *tabs = panel.findChild<QTabBar *>("projectWorkflowTabs");
    const auto listed = [&] {
        QStringList names;
        if (auto *list = explorer ? explorer->findChild<QListWidget *>("projectWorkflows") : nullptr)
            for (int i = 0; i < list->count(); ++i) names << list->item(i)->text();
        names.sort();
        return names;
    };
    check(explorer && explorer->isVisible() && crumb && crumb->isVisible() && crumb->text() == "Invoice sorter",
          "an open workflow shows the project's breadcrumb and explorer");
    check(listed() == QStringList{"Rename files", "Sort invoices"},
          qUtf8Printable("the explorer lists only the project's workflows: " + listed().join(", ")));
    check(tabs && tabs->isVisible() && tabs->count() == 1 && tabs->tabText(0) == "Sort invoices",
          "the open workflow has a tab");
    if (!explorer || !tabs) return;
    auto *list = explorer->findChild<QListWidget *>("projectWorkflows");
    for (int i = 0; list && i < list->count(); ++i)
        if (list->item(i)->text() == "Rename files") emit list->itemActivated(list->item(i));
    pump(120);
    check(tabs->count() == 2 && tabs->tabText(tabs->currentIndex()) == "Rename files",
          "choosing a workflow in the explorer opens it in a second tab");
    tabs->setCurrentIndex(0);
    pump(80);
    check(visibleText(panel, "Sort invoices") && tabs->tabText(tabs->currentIndex()) == "Sort invoices",
          "a workflow tab switches the canvas back");
    if (!captures.isEmpty()) {
        QDir().mkpath(captures);
        for (const bool dark : {true, false}) {
            Theme::setDark(dark);
            pump(150);
            panel.grab().save(QDir(captures).filePath(QString("blueprints-open-project-%1.png").arg(dark ? "dark" : "light")));
        }
        Theme::setDark(original);
    }
    auto *closeFirst = qobject_cast<QAbstractButton *>(tabs->tabButton(0, QTabBar::RightSide));
    check(closeFirst && closeFirst->objectName() == "projectTabClose" && closeFirst->accessibleName() == "Close Sort invoices",
          "each workflow tab has a themed close button named for its workflow");
    if (closeFirst) closeFirst->click();
    pump(80);
    check(tabs->count() == 1 && tabs->tabText(0) == "Rename files" && visibleText(panel, "Rename files"),
          "closing the current tab opens the next one");

    preview.moveToProject(renameId, "fixture-reports", [](const QJsonObject &, const QString &) {});
    pump(80);
    check(listed() == QStringList{"Sort invoices"}, qUtf8Printable("a workflow moved to another project leaves the explorer: "
                                                                   + listed().join(", ")));

    const auto *missing = explorer->findChild<QLabel *>("projectFilesMissing");
    const auto *reveal = explorer->findChild<QWidget *>("projectFilesReveal");
    check(missing && missing->isVisible() && missing->text().contains("~/Magnite/projects/invoice-sorter") && reveal
              && !reveal->isVisible(),
          "a missing project folder is named from ~ and offers no Show in folder");

    panel.resize(1000, 800);
    pump(80);
    check(!explorer->isVisible() && crumb->isVisible() && tabs->isVisible(),
          "a narrow panel hides the explorer but keeps the breadcrumb and tabs");
    panel.resize(1280, 800);
    pump(80);
    check(explorer->isVisible(), "widening the panel brings the explorer back");

    QPushButton *back = nullptr;
    for (auto *button : panel.findChildren<QPushButton *>("projectBack")) if (button->isVisible()) back = button;
    if (back) back->click();
    pump(80);
    auto *launcher = panel.findChild<QWidget *>("projectLauncher");
    auto *projects = panel.findChild<QTreeWidget *>("projectList");
    check(back && launcher && launcher->isVisible() && projects && projects->currentItem()
              && projects->currentItem()->data(0, Qt::AccessibleTextRole) == "Invoice sorter",
          "Projects returns to the launcher with the same project selected");
    preview.deleteBlueprint(sorterId);
    preview.deleteBlueprint(renameId);
    preview.setCurrentProject({});
    pump(30);
}

// The strip, tabs and explorer follow every change: another project's workflow, a rename, a move, a delete, a
// finished run and the files on disk. The launcher draws the newest workflow and says what a folder holds.
void checkProjectSync(BlueprintPreview &preview) {
    preview.setCurrentProject({});
    const auto workflow = [&](const QString &name, const QString &project) {
        auto graph = preview.example();
        graph["id"] = BlueprintPreview::id();
        graph["name"] = name;
        graph["project_id"] = project;
        preview.saveBlueprint(graph);
        return graph["id"].toString();
    };
    const auto first = workflow("Read invoices", "fixture-invoices");
    const auto second = workflow("File invoices", "fixture-invoices");
    const auto report = workflow("Quarter totals", "fixture-reports");
    BlueprintPanel panel(&preview);
    panel.resize(1060, 720);   // the panel's size in the window's default size
    panel.show();
    pump(60);
    auto *launcher = panel.findChild<BlueprintLauncher *>("projectLauncher");
    auto *graph = panel.findChild<QGraphicsView *>("projectGraph");
    if (!launcher || !graph) { check(false, "the launcher has a workflow preview"); return; }
    launcher->select("fixture-invoices");
    pump(120);
    const auto drawn = [&] {
        const auto image = graph->grab().toImage();
        QSet<QRgb> colors;
        for (int y = 0; y < image.height(); y += 2)
            for (int x = 0; x < image.width(); x += 2) colors.insert(image.pixel(x, y));
        const auto content = graph->mapFromScene(graph->scene()->itemsBoundingRect()).boundingRect();
        return graph->isVisible() && colors.size() > 6 && graph->viewport()->rect().contains(content)
            && content.width() > graph->viewport()->width() / 2;
    };
    check(drawn(), "the launcher draws the selected project's newest workflow, whole and at a readable size");
    int counted = -1;
    for (const auto &value : preview.projects())
        if (value.toObject()["id"] == "fixture-invoices") counted = value.toObject()["workflow_count"].toInt();
    check(counted == 2, qUtf8Printable(QString("a sample project counts the workflows it has: %1").arg(counted)));
    const auto *note = panel.findChild<QLabel *>("projectNote");
    check(note && note->text().contains("stay in Magnite") && !note->text().contains("run history live together"),
          "the launcher says workflows and run history stay in Magnite, not in the folder");

    panel.openProject("fixture-invoices");
    panel.openBlueprint(first);
    pump(80);
    auto *explorer = panel.findChild<BlueprintExplorer *>("projectExplorer");
    auto *crumb = panel.findChild<QPushButton *>("projectCrumb");
    auto *tabs = panel.findChild<QTabBar *>("projectWorkflowTabs");
    auto *toggle = panel.findChild<QPushButton *>("projectExplorerToggle");
    const auto tabNames = [&] {
        QStringList names;
        for (int i = 0; i < tabs->count(); ++i) names << tabs->tabText(i);
        return names;
    };
    check(explorer->isVisible(), "the explorer shows at the window's default size");
    auto *canvas = panel.findChild<BlueprintView *>();
    if (auto *item = canvas->graphScene()->node(preview.example()["nodes"].toArray().first().toObject()["id"].toString()))
        click(canvas->viewport(), viewPoint(*canvas, item->sceneBoundingRect().center()));
    pump(60);
    check(!canvas->selection().isEmpty() && canvas->libraryShown() && !explorer->isVisible(),
          "selecting a node makes room by hiding the explorer, not the node library");
    check(toggle && toggle->isVisible() && !toggle->accessibleName().isEmpty(), "the project strip has an explorer button");
    if (toggle) {
        toggle->click();
        pump(40);
        check(explorer->isVisible(), "the explorer button brings it back");
        toggle->click();
        pump(40);
        check(!explorer->isVisible(), "the explorer button hides it");
        panel.resize(900, 720);
        pump(40);
        toggle->click();
        pump(40);
        check(explorer->isVisible(), "and brings it back in a narrow panel");
        panel.resize(1060, 720);
        pump(40);
    }

    panel.openBlueprint(second);
    pump(60);
    auto renamed = preview.blueprint(second);
    renamed["name"] = "Archive invoices";
    preview.saveBlueprint(renamed);
    pump(40);
    check(tabNames() == QStringList{"Read invoices", "Archive invoices"},
          qUtf8Printable("renaming a workflow renames its tab: " + tabNames().join(", ")));
    preview.moveToProject(first, "fixture-reports", [](const QJsonObject &, const QString &) {});
    pump(40);
    check(tabNames() == QStringList{"Archive invoices"}, qUtf8Printable("a workflow moved away loses its tab: " + tabNames().join(", ")));

    panel.openBlueprint(report);
    pump(80);
    check(preview.currentProject() == "fixture-reports" && crumb->text() == "Quarterly reports"
              && tabNames() == QStringList{"Quarter totals"},
          qUtf8Printable("opening another project's workflow opens that project: " + crumb->text() + " / " + tabNames().join(", ")));
    panel.openBlueprint(first);
    pump(60);
    preview.deleteBlueprint(first);
    pump(40);
    check(tabNames() == QStringList{"Quarter totals"}, qUtf8Printable("a deleted workflow loses its tab: " + tabNames().join(", ")));

    panel.openBlueprint(report);
    pump(60);
    auto *runs = explorer->findChild<QListWidget *>("projectRuns");
    const int before = runs->count();
    QString error;
    const auto sample = preview.fixtures()["samples"].toArray().first().toObject();
    auto longName = preview.blueprint(report);
    longName["name"] = "Quarter totals for every region, every sales team and each month";
    const auto runId = preview.start(longName, BlueprintUi::sampleText(sample), {}, "normal", "Blueprints", &error);
    pump(500);
    check(!runId.isEmpty() && runs->count() == before + 1, qUtf8Printable("a run joins the open project's Runs " + error));
    {
        auto *row = runs->count() ? runs->itemWidget(runs->item(0)) : nullptr;
        auto *name = row ? row->findChild<QLabel *>("projectRunName") : nullptr;
        auto *when = row ? row->findChild<QLabel *>("projectRunAge") : nullptr;
        check(name && when && name->text().endsWith(QStringLiteral("…")) && name->toolTip() == longName["name"].toString()
                  && !when->text().isEmpty() && when->width() >= when->sizeHint().width(),
              qUtf8Printable("a long run name is shortened with an ellipsis and its time stays whole: "
                             + (name ? name->text() : QString("no row")) + " / " + (when ? when->text() : QString())));
    }

    // Files: what the person keeps there is readable, and the tree returns when a missing folder does.
    QTemporaryDir disk;
    const QDir dir(disk.path());
    const auto write = [&](const QString &name) {
        QFile file(dir.filePath("work/" + name));
        QDir().mkpath(QFileInfo(file).path());
        if (file.open(QIODevice::WriteOnly)) file.write("x");
    };
    write("notes.txt");
    write("magnite-project.json");
    QString madeId;
    preview.createProject({{"name", "On disk"}, {"folder", dir.filePath("work")}},
                          [&](const QJsonObject &made, const QString &) { madeId = made["id"].toString(); });
    const auto diskFlow = workflow("Disk flow", madeId);
    panel.openBlueprint(diskFlow);
    auto *files = explorer->findChild<QTreeView *>("projectFiles");
    const auto fileNames = [&] {
        QStringList names;
        for (int i = 0; i < files->model()->rowCount(files->rootIndex()); ++i) {
            const auto index = files->model()->index(i, 0, files->rootIndex());
            names << index.data().toString() + (files->model()->flags(index).testFlag(Qt::ItemIsEnabled) ? "" : " (disabled)");
        }
        names.sort();
        return names;
    };
    check(BlueprintTest::waitFor([&] { return fileNames() == QStringList{"magnite-project.json", "notes.txt"}; }),
          qUtf8Printable("the project's files can be opened: " + fileNames().join(", ")));
    // Some systems report a deleted folder late or not at all; the old files must not come back with it.
    if (auto *model = qobject_cast<QFileSystemModel *>(files->model())) model->setOption(QFileSystemModel::DontWatchForChanges);
    QDir(dir.filePath("work")).removeRecursively();
    preview.refreshProjects();
    pump(200);
    check(!files->isVisible(), "a deleted folder hides the file list");
    write("back.txt");
    preview.refreshProjects();
    check(BlueprintTest::waitFor([&] { return files->isVisible() && fileNames() == QStringList{"back.txt"}; }),
          qUtf8Printable("a restored folder lists its own files: " + fileNames().mid(0, 5).join(", ")));

    // An empty project's "No workflows yet" is a note, not a workflow.
    preview.deleteBlueprint(diskFlow);
    int activated = 0;
    QObject::connect(explorer, &BlueprintExplorer::workflowActivated, [&] { ++activated; });
    auto *list = explorer->findChild<QListWidget *>("projectWorkflows");
    explorer->setProject(madeId, {});
    pump(30);
    if (list->count() == 1) emit list->itemClicked(list->item(0));
    check(list->count() == 1 && list->item(0)->text() == "No workflows yet" && activated == 0,
          "No workflows yet opens nothing");
    preview.deleteProject(madeId, [](const QJsonObject &, const QString &) {});
    preview.deleteBlueprint(second);
    preview.deleteBlueprint(report);
    preview.setCurrentProject({});
    pump(30);
}

// Managing projects from the launcher (edit, export, delete, import) and moving a workflow between projects
// from the library, the explorer and the editor's menu.
void checkProjectActions(BlueprintPreview &preview, const QString &captures) {
    preview.setCurrentProject({});
    const auto workflow = [&](const QString &name, const QString &project) {
        auto graph = preview.example();
        graph["id"] = BlueprintPreview::id();
        graph["name"] = name;
        graph["project_id"] = project;
        preview.saveBlueprint(graph);
        return graph["id"].toString();
    };
    QString madeId;
    preview.createProject({{"name", "Contracts"}, {"description", "Signed contracts."}, {"tint", "blue"}},
                          [&](const QJsonObject &made, const QString &) { madeId = made["id"].toString(); });
    const auto read = workflow("Read contracts", madeId);
    const auto sort = workflow("Sort contracts", madeId);
    BlueprintPanel panel(&preview);
    panel.resize(1060, 720);
    panel.show();
    pump(60);
    auto *launcher = panel.findChild<BlueprintLauncher *>("projectLauncher");
    auto *list = panel.findChild<QTreeWidget *>("projectList");
    auto *importButton = panel.findChild<QPushButton *>("projectImport");
    auto *more = panel.findChild<QPushButton *>("projectMore");
    check(importButton && importButton->isVisible() && importButton->text() == "Import…", "the launcher offers Import…");
    check(more && more->isVisible() && !more->accessibleName().isEmpty(), "the selected project has a ⋯ menu");
    const auto openMore = [&] { if (more) more->click(); };
    const auto nameOf = [&](const QString &id) { return preview.project(id)["name"].toString(); };

    launcher->select("fixture-workflows");
    pump(40);
    QString homeId = launcher->selected();
    for (const auto &value : preview.projects())
        if (value.toObject()["name"] == "My workflows") homeId = value.toObject()["id"].toString();
    launcher->select(homeId);
    pump(40);
    const auto builtin = useMenu(&panel, openMore);
    check(builtin == QStringList{"Edit details…", "Export…", "- Delete project…"},
          qUtf8Printable("a built-in project can be edited and exported, not deleted: " + builtin.join(", ")));
    launcher->select(madeId);
    pump(40);
    const auto choices = useMenu(&panel, openMore);
    check(choices == QStringList{"Edit details…", "Export…", "Delete project…"},
          qUtf8Printable("a project can be edited, exported and deleted: " + choices.join(", ")));
    const auto rowMenu = useMenu(&panel, [&] {
        if (auto *item = list->currentItem()) emit list->customContextMenuRequested(list->visualItemRect(item).center());
    });
    check(rowMenu == QStringList{"Open project"} + choices, qUtf8Printable("right-clicking a row offers the same: " + rowMenu.join(", ")));

    // Six rows fit this window, so the list shows them all instead of scrolling over the empty space below.
    QString extraId;
    preview.createProject({{"name", "Travel receipts"}}, [&](const QJsonObject &made, const QString &) { extraId = made["id"].toString(); });
    pump(60);
    const auto *lastRow = list->topLevelItem(list->topLevelItemCount() - 1);
    check(list->topLevelItemCount() == 6 && list->verticalScrollBar()->maximum() == 0
              && list->viewport()->rect().contains(list->visualItemRect(lastRow)),
          "the project list grows with its rows before it scrolls");
    preview.deleteProject(extraId, [](const QJsonObject &, const QString &) {});
    pump(40);

    // Edit details… is the New project dialog without a folder or template.
    const auto dialog = [&]() -> QDialog * {
        for (auto *found : panel.findChildren<QDialog *>("blueprintEditProject")) if (found->isVisible()) return found;
        return nullptr;
    };
    useMenu(&panel, openMore, "Edit details…");
    auto *form = dialog();
    auto *name = form ? form->findChild<QLineEdit *>("projectNameField") : nullptr;
    auto *description = form ? form->findChild<QPlainTextEdit *>("projectDescriptionField") : nullptr;
    auto *submit = form ? form->findChild<QPushButton *>("projectCreate") : nullptr;
    QString tint;
    if (form)
        for (auto *swatch : form->findChildren<QAbstractButton *>("projectTint"))
            if (swatch->isChecked()) tint = swatch->property("tint").toString();
    check(name && name->text() == "Contracts" && description && description->toPlainText() == "Signed contracts." && tint == "blue"
              && submit && submit->text() == "Save" && !form->findChild<QLineEdit *>("projectFolderField")
              && !form->findChild<QComboBox *>("projectTemplate"),
          "Edit details… shows the project's name, description and tint, and no folder or template");
    if (form && name && submit) {
        check(TextFit::clippedText(form).isEmpty(), qUtf8Printable(TextFit::describe("Default", "Edit project", TextFit::clippedText(form))));
        if (!captures.isEmpty()) form->grab().save(QDir(captures).filePath("blueprints-edit-project-dark.png"));
        name->setText("Invoice sorter");
        submit->click();
        pump(60);
        auto *error = form->findChild<QLabel *>("projectNameError");
        check(dialog() == form && error && error->isVisible(), "a name another project has is refused under the name");
        name->setText("Client contracts");
        submit->click();
        pump(80);
    }
    check(!dialog() && nameOf(madeId) == "Client contracts" && launcher->isVisible() && launcher->selected() == madeId
              && list->currentItem() && list->currentItem()->data(0, Qt::AccessibleTextRole) == "Client contracts",
          "saving renames the project in the launcher and leaves it selected");

    // Moving: every other project except Examples, which holds the bundled ones.
    panel.openProject(madeId);
    pump(60);
    auto *sortRow = libraryRow(panel, "Sort contracts");
    auto *moveButton = sortRow ? visibleNamed<QPushButton>(*sortRow, "Blueprint actions") : nullptr;
    check(moveButton != nullptr, "a library row has a ⋯ menu that can move it");
    QStringList targets;
    for (const auto &entry : useMenu(&panel, [&] { if (moveButton) moveButton->click(); }, "Invoice sorter"))
        if (entry.startsWith("› ")) targets << entry.mid(2);
    check(targets == QStringList{"My workflows", "Invoice sorter", "Quarterly reports"},
          qUtf8Printable("it lists the other projects: " + targets.join(", ")));
    check(preview.projectOf(preview.blueprint(sort)) == "fixture-invoices" && !visibleText(panel, "Sort contracts"),
          "choosing one moves the workflow there and out of this library");
    preview.moveToProject(sort, madeId, [](const QJsonObject &, const QString &) {});

    panel.openBlueprint(read);
    pump(60);
    panel.openBlueprint(sort);
    pump(80);
    auto *explorer = panel.findChild<BlueprintExplorer *>("projectExplorer");
    auto *workflows = explorer->findChild<QListWidget *>("projectWorkflows");
    auto *tabs = panel.findChild<QTabBar *>("projectWorkflowTabs");
    const auto inExplorer = useMenu(&panel, [&] {
        emit workflows->customContextMenuRequested(workflows->visualItemRect(workflows->item(0)).center());
    });
    check(inExplorer.mid(0, 2) == QStringList{"Open", "Move to project"} && inExplorer.contains("› Invoice sorter")
              && inExplorer.last() == "Delete blueprint…",
          qUtf8Printable("right-clicking a workflow in the explorer offers open, move and delete: " + inExplorer.join(", ")));
    auto *bar = panel.findChild<QWidget *>("blueprintTopBar");
    const auto inEditor = useMenu(&panel, [&] {
        if (auto *button = bar ? visibleNamed<QPushButton>(*bar, "More blueprint actions") : nullptr) button->click();
    }, "Quarterly reports");
    check(inEditor.contains("Move to project") && inEditor.contains("› Quarterly reports"),
          qUtf8Printable("the editor's ⋯ menu moves the open workflow: " + inEditor.join(", ")));
    check(preview.projectOf(preview.blueprint(sort)) == "fixture-reports" && preview.currentProject() == madeId
              && tabs->count() == 1 && tabs->tabText(0) == "Read contracts" && bar && visibleText(*bar, "Read contracts"),
          "moving the open workflow away shows the next tab, still in this project");

    // Delete says what happens to the workflows and the folder.
    for (auto *button : panel.findChildren<QPushButton *>("projectBack")) if (button->isVisible()) button->click();
    pump(60);
    launcher->select(madeId);
    pump(40);
    QString asked;
    const auto answer = [&](const char *button) {
        QTimer::singleShot(60, &panel, [&asked, button] {
            auto *box = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!box) return;
            if (auto *body = box->findChild<QLabel *>("appMessageBody")) asked = body->text();
            if (auto *choice = visibleButton(*box, button)) choice->click(); else box->reject();
        });
    };
    answer("Cancel");
    useMenu(&panel, openMore, "Delete project…");
    pump(60);
    check(asked.contains("Client contracts") && asked.contains("1 workflow moves to My workflows")
              && asked.contains("~/Magnite/projects/contracts") && !preview.project(madeId).isEmpty(),
          qUtf8Printable("Delete project… says where the workflow and the files go, and Cancel keeps it: " + asked));
    answer("Delete");
    useMenu(&panel, openMore, "Delete project…");
    pump(80);
    check(preview.project(madeId).isEmpty() && preview.projectOf(preview.blueprint(read)) == homeId && launcher->isVisible()
              && !launcher->selected().isEmpty() && launcher->selected() != madeId,
          "deleting it moves its workflow to My workflows and selects another project");
    for (const int size : {1, 2}) {
        QSettings().setValue("appearance/interfaceSize", size);
        Theme::applyPreferences();
        pump(80);
        check(TextFit::clippedText(launcher).isEmpty(), qUtf8Printable(TextFit::describe(TextFit::sizeName(size), "launcher at 1060px",
                                                                                         TextFit::clippedText(launcher))));
    }
    QSettings().setValue("appearance/interfaceSize", 1);
    Theme::applyPreferences();
    preview.deleteProject(madeId, [](const QJsonObject &, const QString &) {});
    preview.deleteBlueprint(read);
    preview.deleteBlueprint(sort);
    preview.setCurrentProject({});
    pump(30);
}

// The Run tab inside an open project: where it is reached from and how it follows the chosen workflow.
void checkRunTab(BlueprintPreview &preview, const QString &captures) {
    preview.setCurrentProject({});
    const auto workflow = [&](const QString &name) {
        auto graph = preview.example();
        graph["id"] = BlueprintPreview::id();
        graph["name"] = name;
        graph["revision"] = 1;
        graph["dirty"] = false;
        graph["project_id"] = "fixture-invoices";
        preview.saveBlueprint(graph);
        return graph["id"].toString();
    };
    const auto first = workflow("Read invoices");
    const auto second = workflow("File invoices");
    BlueprintPanel panel(&preview);
    panel.resize(1240, 760);
    panel.show();
    panel.openProject("fixture-invoices");
    pump(60);
    auto *readRow = libraryRow(panel, "Read invoices");
    const auto rowActions = useMenu(&panel, [&] {
        if (auto *more = readRow ? visibleNamed<QPushButton>(*readRow, "Blueprint actions") : nullptr) more->click();
    }, "Run");
    check(rowActions.contains("Run") && !visibleButton(panel, "Run a workflow"), "each saved workflow in the project has its own Run action");
    pump(80);
    auto *picker = visibleNamed<QComboBox>(panel, "Workflow");
    auto *bar = panel.findChild<BlueprintTopBar *>();
    const auto chosen = [&] { return picker ? picker->currentData().toString() : QString(); };
    check(panel.showingRunTab() && chosen() == first, "it opens that workflow's Run tab");
    check(visibleNamed<QPushButton>(*bar, "Run tab") && !visibleButton(*bar, "Test cases")
              && !visibleNamed<QPushButton>(*bar, "Open in Conversation"),
          "the editor bar has a Run tab in place of Test cases and Open in Conversation");
    if (auto *explorer = panel.findChild<BlueprintExplorer *>("projectExplorer")) emit explorer->workflowActivated(second);
    pump(80);
    check(panel.showingRunTab() && chosen() == second, "choosing a workflow in the explorer stays on the Run tab");
    if (picker) picker->setCurrentIndex(picker->findData(first));
    pump(80);
    auto *tabs = panel.findChild<QTabBar *>("projectWorkflowTabs");
    check(panel.showingRunTab() && tabs && tabs->tabText(tabs->currentIndex()) == "Read invoices",
          "choosing one in the picker selects its tab");
    if (auto *start = visibleButton(panel, "Start run")) start->click();
    const auto runs = preview.runs(first);
    const auto runId = runs.isEmpty() ? QString() : runs.first().toObject()["id"].toString();
    check(!runId.isEmpty() && waitForState(preview, runId, "passed") && visibleText(panel, runId), "a run started here shows its steps");
    bool cards = false, stretched = false;
    for (auto *card : panel.findChildren<QFrame *>("blueprintStepCard")) {
        if (!card->isVisible()) continue;
        cards = true;
        stretched |= card->height() > card->sizeHint().height() + 2;
    }
    check(cards && !stretched, "closed step cards are as tall as their header, however tall the page is");
    const auto clipped = TextFit::clippedText(&panel);
    check(clipped.isEmpty(), qPrintable("the Run tab shows its text in full" + (clipped.isEmpty() ? QString() : " — " + clipped.join("; "))));
    if (!captures.isEmpty()) {
        const bool dark = Theme::isDark();
        for (const bool mode : {true, false}) {
            Theme::setDark(mode);
            pump(200);
            panel.grab().save(QDir(captures).filePath(mode ? "project-run-tab-dark.png" : "project-run-tab-light.png"));
        }
        Theme::setDark(dark);
        pump(60);
    }
    if (auto *history = visibleButton(panel, "Run history")) history->click();
    pump(60);
    check(visibleButton(panel, "Inspect"), "Run history lists it");
    if (auto *inspect = visibleButton(panel, "Inspect")) inspect->click();
    pump(80);
    check(panel.showingRunTab() && visibleText(panel, runId), "and opens it again on the Run tab");
    if (auto *build = visibleButton(panel, "Build")) build->click();
    pump(40);
    panel.openBlueprint(second);
    pump(80);
    check(!panel.showingRunTab(), "opening a workflow from elsewhere still shows its canvas");
    preview.deleteBlueprint(first);
    preview.deleteBlueprint(second);
    preview.setCurrentProject({});
}

int runBlueprintEditorChecks(const QString &captures) {
    g_failures = 0;
    const bool original = Theme::isDark();
    Theme::setDark(true);
    BlueprintPreview preview(nullptr, false);
    checkStyle();
    checkLauncher(preview, captures);
    checkNewProject(preview, captures);
    checkOpenProject(preview, captures);
    checkProjectSync(preview);
    checkRunTab(preview, captures);
    checkProjectActions(preview, captures);
    checkScene(preview);
    checkView(preview);
    checkConnecting(preview);
    checkPanelCanvas(preview);
    checkOverlays(preview);
    checkShell(preview, captures);
    checkFieldWidgets(preview);
    checkInspector(preview);
    checkLibrary(preview);
    checkFilesNodes(captures);
    checkWorkflowNodes();
    checkFlowNodes();
    checkDataHelpers();
    checkQuickAdd(preview);
    checkCanvasRun(preview);
    checkDetails(preview);
    checkPolish(preview, captures);
    checkReviewFixes(preview);
    checkWorkspaceFixes(preview, captures);
    checkModelInspectorFit(preview, captures);
    checkWarningBar(preview, captures);
    Theme::setDark(original);
    fprintf(stderr, "[blueprint-editor] %s (%d failures)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures;
}
