#pragma once

#include <QTabBar>

// The open workflows of a project: even, rounded tabs of one height, each with its name and its close button
// inside the tab. Long names are shortened; the tooltip has them in full.
class WorkflowTabs : public QTabBar {
public:
    static constexpr int kHeight = 32;
    static constexpr int kCloseSize = 20;

    explicit WorkflowTabs(QWidget *parent = nullptr);
    void setCloseButton(int index, QWidget *button);
    // The painted tab, without the space to the next one.
    QRect card(int index) const { return tabRect(index).adjusted(0, 0, -kGap, 0); }

protected:
    QSize tabSizeHint(int index) const override;
    QSize minimumTabSizeHint(int index) const override { return tabSizeHint(index); }
    void tabLayoutChange() override { placeButtons(); }
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    static constexpr int kGap = 6, kPad = 12, kBeside = 6, kMostText = 210;
    void placeButtons();
    QFont face() const;
};
