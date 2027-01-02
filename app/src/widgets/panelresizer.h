#pragma once

#include <QPointer>
#include <QString>
#include <QWidget>
#include <functional>

class MotionValue;

// A handle over a side panel's inner edge that drags the panel wider or narrower. The width is kept per panel
// (QSettings "panels/<key>"); a double click goes back to the designed one. The handle floats over the edge, so
// it takes no room in the layout, and it never squeezes the workspace beside the panel below what that needs.
class PanelResizer : public QWidget {
public:
    struct Limits {
        int normal = 0;          // the designed width; 0 leaves the panel to its layout until it is dragged
        int least = 0, most = 0;
        int rest = 360;          // what the content beside the panel keeps
    };
    // `edge` is the side of the panel that moves: Qt::RightEdge for a panel on the left, Qt::LeftEdge on the right.
    PanelResizer(QWidget *panel, Qt::Edge edge, const QString &key, const Limits &limits);

    // The designed width changes with the window in some panels, and the least width with the text size.
    void setNormal(int width);
    void setLeast(int width);
    // The visible edge sits this far inside the panel's box (a floating panel's shadow).
    void setInset(int inset) { m_inset = inset; place(); }
    // Off while something else sets the panel's width (the collapsed sidebar).
    void setActive(bool active);
    void onChanged(std::function<void(int)> changed) { m_changed = std::move(changed); }
    // The width the panel has now or gets when it is shown.
    int panelWidth() const;
    bool chosen() const { return m_chosen > 0; }
    void reset();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    void adopt();    // follows the panel into its parent
    void place();
    void apply();
    int room() const;   // the widest the panel may be in the window as it is
    QString settingsKey() const { return QStringLiteral("panels/") + m_key; }

    QPointer<QWidget> m_panel;
    Qt::Edge m_edge;
    QString m_key;
    Limits m_limits;
    int m_chosen = 0;
    int m_inset = 0;
    int m_wasLeast, m_wasMost;   // the panel's own limits, put back by reset() when there is no designed width
    bool m_active = true;
    bool m_dragging = false;
    int m_grabX = 0, m_grabWidth = 0;
    std::function<void(int)> m_changed;
    MotionValue *m_glow;
};
