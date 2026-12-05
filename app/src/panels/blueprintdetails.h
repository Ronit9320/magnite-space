#pragma once

#include "widgets/floatingpanel.h"

#include <QJsonObject>

class BlueprintPreview;
class QButtonGroup;
class QHBoxLayout;
class QLabel;
class QScrollArea;
class QVBoxLayout;

// A small movable window that explains a node: what it does, its pins and its last run.
class BlueprintDetails : public FloatingPanel {
    Q_OBJECT
public:
    explicit BlueprintDetails(const BlueprintPreview &preview, QWidget *parent = nullptr);

    // node is empty for a library entry; anchor is the rectangle (in the parent) it opens beside.
    void showFor(const QString &operation, const QJsonObject &node, const QJsonObject &graph,
                 const QJsonObject &lastStep, const QRect &anchor);
    // Shows a canvas node's current name, wires and last run, keeping the open tab and the window's place.
    void refresh(const QJsonObject &node, const QJsonObject &graph, const QJsonObject &lastStep);
    // The explanations for every operation, keyed by operation id (from :/blueprints/node-docs.json).
    static QJsonObject docs();
    // The canvas node the window describes, or empty for a library entry.
    QString nodeId() const { return m_graph.isEmpty() ? QString() : m_nodeId; }

signals:
    void editRequested(const QString &nodeId);
    void testRequested(const QString &nodeId);
    void addRequested();

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void fill(const QString &operation, const QJsonObject &node, const QJsonObject &graph, const QJsonObject &lastStep);
    void place(const QRect &anchor);
    void showTab(int tab);
    // The part of the canvas the floating panels leave free, in the parent's coordinates.
    QRect area() const;
    // Makes the window as tall as the open tab needs, up to the free canvas height, keeping its top edge.
    void fit();

    const BlueprintPreview &m_preview;
    QWidget *m_header;
    QLabel *m_glyph;
    QLabel *m_title;
    QLabel *m_subtitle;
    QButtonGroup *m_tabs;
    QWidget *m_pages;  // the three tab pages, of which one is shown
    QScrollArea *m_scroll;
    QWidget *m_foot;
    QVBoxLayout *m_overview;
    QVBoxLayout *m_ports;
    QVBoxLayout *m_lastRun;
    QWidget *m_lastRunTab;
    QHBoxLayout *m_footer;
    QString m_nodeId;
    QJsonObject m_graph;
    QJsonObject m_lastStep;
    QPoint m_dragFrom;
};
