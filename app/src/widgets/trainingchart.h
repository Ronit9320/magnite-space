#pragma once

#include <QJsonArray>
#include <QWidget>
#include <QPointer>

// Draws raw scalar samples at their actual optimiser steps. No synthetic points.
class QVariantAnimation;
class QLabel;
class Button;
class QDialog;

class TrainingChart : public QWidget {
    Q_OBJECT
public:
    explicit TrainingChart(const QString &metric, QWidget *parent = nullptr);
    void setHistory(const QJsonArray &history, int totalSteps = 0);
    void setComparison(const QJsonArray &first, const QJsonArray &second, int totalSteps = 0);
    void setSmoothing(bool enabled);
    // The displayed curve for measured values: an average over about a twentieth of them, so a run reads the
    // same whether it has 300 steps or 3,000. Short histories are barely changed. Home's sparkline uses it too.
    static QList<double> smoothed(const QList<double> &values);
    // The last step on the axis: a little ahead of a live run, reaching the planned end as the run does.
    double lastAxisStep() const { return stepRange(samples()).second; }
    // The value axis (low, high) the chart last painted; for the checks.
    QPair<double, double> valueAxis() const { return m_valueAxis; }
    int sampleCount() const;
    bool isAnimating() const;
    QSize minimumSizeHint() const override { return {180, 150}; }
    // Opens this graph in a larger, resizable window (the chart's ⋯ menu).
    void expand();
protected:
    void paintEvent(QPaintEvent *) override;
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    bool event(QEvent *event) override;
private:
    struct Sample { double step; double value; QString key; };
    QList<Sample> samples() const;
    QRectF plotRect() const;
    void updateHover();
    void syncExpanded();
    QPair<double, double> stepRange(const QList<Sample> &values) const;
    bool m_canExpand = true;   // false for the chart inside the expanded window
    QPointer<QDialog> m_expandedDialog;
    QPointer<TrainingChart> m_expandedChart;
    QString m_metric;
    QJsonArray m_history;
    int m_totalSteps = 0;
    QVariantAnimation *m_animation;
    double m_reveal = 1.0;
    double m_fromStep = 0;
    bool m_comparison = false;
    bool m_smoothed = false;
    double m_hoverX = -1;
    QPointF m_hoverPosition{-1,-1};
    QLabel *m_hoverLabel = nullptr;
    QPair<double, double> m_valueAxis{0, 0};
};
