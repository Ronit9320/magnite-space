#include "widgets/settingswindow.h"
#include "trainingchart.h"
#include "theme.h"
#include "widgets/button.h"
#include <QDialog>
#include <QVBoxLayout>

#include <QHelpEvent>
#include <QMouseEvent>
#include <QVariantAnimation>
#include <QSettings>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QLabel>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
// The smallest round interval (1, 2, 2.5 or 5 times a power of ten) at least `raw` wide; 2.5 only where fractions are fine.
double niceTick(double raw, bool allowQuarter) {
    if (!(raw>0) || !std::isfinite(raw)) return 1;
    const double magnitude=std::pow(10,std::floor(std::log10(raw)));
    for (double factor : {1.0, 2.0, 2.5, 5.0, 10.0}) {
        if (factor==2.5 && (!allowQuarter || magnitude<1e-12)) continue;
        if (factor*magnitude>=raw*(1-1e-9)) return factor*magnitude;
    }
    return 10*magnitude;
}
}

TrainingChart::TrainingChart(const QString &metric, QWidget *parent)
    : QWidget(parent), m_metric(metric), m_animation(new QVariantAnimation(this)) {
    m_animation->setDuration(550);
    m_animation->setStartValue(0.0); m_animation->setEndValue(1.0);
    m_animation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_animation,&QVariantAnimation::valueChanged,this,[this](const QVariant &value) {
        m_reveal=value.toDouble();
        if (QSettings().value("appearance/studio3ReducedMotion",false).toBool()) {
            m_animation->stop(); m_reveal=1.0;
        }
        update();
    });
    setMouseTracking(true);
    setMinimumHeight(150);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAccessibleName(metric == "loss" ? "Training and validation loss" :
                      metric == "learning_rate" ? "Learning rate" : metric == "step_rate" ? "Measured throughput in steps per second" : "Gradient norm");
    m_hoverLabel=new QLabel(this); m_hoverLabel->setObjectName("trainingChartHover");
    m_hoverLabel->setAccessibleName("Measured chart values"); m_hoverLabel->setTextFormat(Qt::PlainText);
    m_hoverLabel->setAttribute(Qt::WA_TransparentForMouseEvents); m_hoverLabel->setFocusPolicy(Qt::NoFocus); m_hoverLabel->hide();
}

void TrainingChart::setHistory(const QJsonArray &history, int totalSteps) {
    if (m_comparison) { m_comparison=false; syncExpanded(); update(); }
    if (m_history == history && m_totalSteps == qMax(0,totalSteps)) return;
    const auto previous=samples();
    m_fromStep=previous.isEmpty() ? 0 : previous.last().step;
    m_animation->stop();
    m_history = history;
    m_totalSteps = qMax(0, totalSteps);
    const auto values = samples();
    setAccessibleDescription(values.isEmpty() ? "Waiting for measured samples." :
        QString("%1 measured samples. Latest: step %2, %3 = %4.")
            .arg(values.size()).arg(values.last().step).arg(values.last().key)
            .arg(values.last().value, 0, 'g', 6));
    m_reveal=1.0;
    if (!values.isEmpty() && isVisible() && !QSettings().value("appearance/studio3ReducedMotion",false).toBool())
        { m_reveal=0.0; m_animation->start(); }
    syncExpanded();
    updateHover(); update();
}

bool TrainingChart::isAnimating() const { return m_animation->state()==QAbstractAnimation::Running; }
void TrainingChart::setComparison(const QJsonArray &first, const QJsonArray &second, int totalSteps) {
    QJsonArray combined=first;
    for (const auto &value : second) {
        const auto source=value.toObject();
        QJsonObject row{{"step",source["step"]}};
        for (const auto &key : {"loss","eval_loss","learning_rate","grad_norm","step_rate"})
            if (source.contains(key)) row["compare_"+QString(key)]=source[key];
        combined.append(row);
    }
    setHistory(combined,totalSteps);
    m_comparison=true;
    syncExpanded();
    updateHover(); update();
}
void TrainingChart::setSmoothing(bool enabled) {
    m_smoothed = enabled;
    syncExpanded();
    update();
}

void TrainingChart::syncExpanded() {
    if (!m_expandedChart) return;
    m_expandedChart->setHistory(m_history, m_totalSteps);
    m_expandedChart->m_comparison = m_comparison;
    m_expandedChart->setSmoothing(m_smoothed);
    m_expandedChart->updateHover();
    m_expandedChart->update();
}

void TrainingChart::expand() {
    if (m_expandedDialog) {
        m_expandedDialog->show();
        m_expandedDialog->raise();
        m_expandedDialog->activateWindow();
        return;
    }
    auto *dialog = new SettingsDetailDialog(this);
    dialog->setObjectName("trainingChartExpanded");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(accessibleName());
    dialog->resize(900, 520);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(24, 22, 24, 20);
    auto *heading = new QHBoxLayout;
    auto *title = new QLabel(dialog->windowTitle(), dialog);
    title->setObjectName("hubDialogTitle");
    title->setProperty("windowDragRegion", true);
    heading->addWidget(title, 1);
    heading->addWidget(Ui::dialogCloseButton(dialog));
    layout->addLayout(heading);
    m_expandedDialog = dialog;
    m_expandedChart = new TrainingChart(m_metric, dialog);
    m_expandedChart->m_canExpand=false;
    layout->addWidget(m_expandedChart);
    auto *close = new Button("Close", dialog);
    layout->addWidget(close, 0, Qt::AlignRight);
    connect(close, &QPushButton::clicked, dialog, &QDialog::close);
    syncExpanded();
    dialog->show();
}

void TrainingChart::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    updateHover();
}

QPair<double, double> TrainingChart::stepRange(const QList<Sample> &values) const {
    // Polling retains only the most recent history: the axis starts at the first step still held. It ends a quarter
    // beyond the latest step, at most at the planned last one, so a live run's line stops where it has got to and a
    // dotted projection runs on (TR6), while the first few hundred steps of a long run are not squeezed into a sliver.
    if (values.isEmpty()) return {0, 1};
    const double first = values.first().step;
    double last = values.last().step;
    // Only when the held history starts near the run's beginning: a long run whose early steps were trimmed keeps the
    // measured window, or its curve would be squeezed into a sliver.
    if (!m_comparison && m_totalSteps > last && first <= m_totalSteps * 0.05)
        last = qMin<double>(m_totalSteps, last + qMax(1.0, std::ceil(last * 0.25)));
    return first == last ? qMakePair(qMax(0.0, first - 1), first + 1)
                         : qMakePair(first, last);
}

void TrainingChart::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (sampleCount()>0 && !QSettings().value("appearance/studio3ReducedMotion",false).toBool()) {
        m_fromStep=0; m_reveal=0.0; m_animation->start();
    }
}
void TrainingChart::hideEvent(QHideEvent *event) {
    m_animation->stop(); m_reveal=1.0; m_hoverX=-1; m_hoverPosition={-1,-1}; m_hoverLabel->hide();
    QWidget::hideEvent(event);
}

QList<TrainingChart::Sample> TrainingChart::samples() const {
    QList<Sample> result;
    for (const auto &value : m_history) {
        const auto row = value.toObject();
        const auto step = row.value("step");
        if (!step.isDouble() || !std::isfinite(step.toDouble()) || step.toDouble() < 0) continue;
        for (const QString &key : {m_metric, m_metric == "loss" ? QString("eval_loss") : QString(),
                                  "compare_"+m_metric, m_metric == "loss" ? QString("compare_eval_loss") : QString()}) {
            if (key.isEmpty()) continue;
            const auto v = row.value(key);
            if (v.isDouble() && std::isfinite(v.toDouble()))
                result.append({step.toDouble(), v.toDouble(), key});
        }
    }
    std::stable_sort(result.begin(), result.end(), [](const Sample &a, const Sample &b) { return a.step < b.step; });
    return result;
}

int TrainingChart::sampleCount() const { return samples().size(); }

QList<double> TrainingChart::smoothed(const QList<double> &values) {
    // An exponential average whose start is corrected for the values it has not seen yet, so one high first loss
    // does not hold the whole early curve up.
    const double keep = 1 - qMin(0.55, 2.0 / (values.size() / 20.0 + 1));
    QList<double> result;
    result.reserve(values.size());
    double sum = 0, weight = 0;
    for (const double value : values) {
        sum = sum * keep + value;
        weight = weight * keep + 1;
        result.append(sum / weight);
    }
    return result;
}

QRectF TrainingChart::plotRect() const {
    QFont axisFont(Theme::monoFont()); axisFont.setPixelSize(11);
    const int left=qMax(42,QFontMetrics(axisFont).horizontalAdvance("-0.0e+00")+8);
    return QRectF(left,35,qMax(1,width()-left-24),qMax(1,height()-67));
}

void TrainingChart::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const auto area = plotRect();
    const auto values = samples();
    QFont font(Theme::monoFont()); font.setPixelSize(11); p.setFont(font);
    QColor grid(Theme::textMuted()); grid.setAlphaF(0.13);
    if (values.isEmpty()) {
        p.setPen(grid);
        for (int i=0; i<5; ++i) {
            const double y = area.top()+area.height()*i/4;
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
        }
        p.setPen(QColor(Theme::textMuted()));
        p.drawText(area, Qt::AlignCenter, "Waiting for measured samples");
        return;
    }
    double low=std::numeric_limits<double>::max(), high=std::numeric_limits<double>::lowest();
    const auto stepBounds = stepRange(values);
    const double minStep = stepBounds.first, maxStep = stepBounds.second;
    const double stepSpan = maxStep - minStep;
    for (const auto &s : values) { low=qMin(low,s.value); high=qMax(high,s.value); }
    // Value axis: round ticks around the measured range, so a curve from 2.1 to 1.3 fills the plot instead of
    // lying flat on a 0-based axis. Loss, rates and norms are never negative, so the axis never goes below 0.
    const double padding = high == low ? qMax(std::abs(high)*0.1, 0.000001) : (high-low)*0.1;
    const double valueTick = niceTick((high-low+2*padding)/4, true);
    const bool nonNegative = low>=0;
    low = std::floor((low-padding)/valueTick)*valueTick;
    if (nonNegative) low = qMax(0.0, low);
    high = std::ceil((high+padding*0.5)/valueTick-1e-9)*valueTick;   // headroom: a flat line never sits on the top rule
    if (high<=low) high=low+valueTick;
    m_valueAxis = {low, high};
    auto point = [&](const Sample &s) { return QPointF(area.left()+(s.step-minStep)/stepSpan*area.width(), area.bottom()-(s.value-low)/(high-low)*area.height()); };
    int decimals=0;
    while (decimals<6 && std::abs(valueTick*std::pow(10,decimals)-std::round(valueTick*std::pow(10,decimals)))>1e-6) ++decimals;
    const int ticks=qRound((high-low)/valueTick);
    for (int i=0; i<=ticks; ++i) {
        const double value=low+valueTick*i;
        const double y = area.bottom()-area.height()*i/ticks;
        p.setPen(grid); p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
        const bool scientific=std::abs(value)>1e-12 && (std::abs(value)<0.001 || std::abs(value)>=10000);
        p.setPen(QColor(Theme::textMuted()));
        p.drawText(QRectF(0,y-9,area.left()-8,18), Qt::AlignRight|Qt::AlignVCenter,
                   std::abs(value)<1e-12 ? (valueTick<0.001 ? QStringLiteral("0") : QString::number(0.0,'f',decimals))
                                         : QString::number(value,scientific?'e':'f',scientific?1:decimals));
    }
    // Step axis: whole steps at a round interval, so every label is distinct and sits on its own step.
    const double stepTick = niceTick(qMax(1.0, stepSpan/7), false);
    for (double s=std::ceil(minStep/stepTick-1e-9)*stepTick; s<=maxStep+1e-9; s+=stepTick) {
        const double x=area.left()+(s-minStep)/stepSpan*area.width();
        p.drawText(QRectF(x-24,area.bottom()+7,48,18),Qt::AlignHCenter,QString::number(s,'f',0));
    }
    double latest=values.last().step;
    const double revealStart=qBound(minStep,m_fromStep,latest);
    const double revealStep=revealStart+(latest-revealStart)*m_reveal;
    p.save();
    p.setOpacity(0.55+0.45*m_reveal);
    p.setClipRect(QRectF(area.left()-3,area.top()-3,area.width()*qBound(0.0,(revealStep-minStep)/stepSpan,1.0)+6,area.height()+6));
    QPointF projectionStart(-1,-1);
    for (const QString &key : {m_metric, m_metric == "loss" ? QString("eval_loss") : QString(),
                              "compare_"+m_metric, m_metric == "loss" ? QString("compare_eval_loss") : QString()}) {
        if (key.isEmpty()) continue;
        // Training solid orange, validation dashed blue (TR6); in a comparison the second run is blue.
        const QColor color(key.startsWith("compare_") || (key == "eval_loss" && !m_comparison) ? Theme::comparisonSeries() : Theme::accentPrimary());
        p.setPen(QPen(color,2,key.endsWith("eval_loss") ? Qt::DashLine : Qt::SolidLine));
        QList<Sample> measured;
        for (const auto &s : values) if (s.key == key) measured << s;
        const auto pathOf=[&point](const QList<Sample> &line) {
            QPainterPath path;
            for (int i=0; i<line.size(); ++i) { if (i) path.lineTo(point(line[i])); else path.moveTo(point(line[i])); }
            return path;
        };
        // Validation has few points, and the learning rate is a schedule rather than a noisy measurement.
        const bool smooth=m_smoothed && !key.endsWith("eval_loss") && !key.endsWith("learning_rate");
        QList<Sample> shown=measured;
        if (smooth) {
            QList<double> raw; for (const auto &s : measured) raw << s.value;
            const auto line=smoothed(raw);
            for (int i=0; i<shown.size(); ++i) shown[i].value=line[i];
            if (!m_comparison) {   // the measured values stay visible, faintly, behind the curve
                QColor faint(color); faint.setAlphaF(0.3);
                p.save(); p.setPen(QPen(faint,1)); p.drawPath(pathOf(measured)); p.restore();
            }
        }
        const QPainterPath path=pathOf(shown);
        const bool first=shown.isEmpty();
        p.drawPath(path);
        if (key==m_metric && !path.isEmpty()) projectionStart=path.currentPosition();
        p.setBrush(color);
        if (!first) p.drawEllipse(path.currentPosition(),3,3);
        p.setBrush(Qt::NoBrush);
    }
    p.restore();
    // The projection: a dotted line from the latest training loss to the end of the axis, along the slope of the
    // last third of the measured samples (never rising: it shows where the run is heading, not a forecast of trouble).
    if (m_metric=="loss" && !m_comparison && m_reveal>=1.0 && projectionStart.x()>=0 && m_totalSteps>latest && maxStep>latest) {
        QList<Sample> recent;
        for (const auto &s : values) if (s.key==m_metric && s.step>=latest-(latest-minStep)/3) recent << s;
        double slope=0;
        if (recent.size()>=2) {
            double meanX=0, meanY=0; for (const auto &s : recent) { meanX+=s.step; meanY+=s.value; }
            meanX/=recent.size(); meanY/=recent.size();
            double num=0, den=0; for (const auto &s : recent) { num+=(s.step-meanX)*(s.value-meanY); den+=(s.step-meanX)*(s.step-meanX); }
            if (den>0) slope=qMin(0.0,num/den);
        }
        const double startValue=low+(area.bottom()-projectionStart.y())/area.height()*(high-low);
        const double endValue=qMax(low,startValue+slope*(maxStep-latest));
        QColor dotted(Theme::textMuted()); p.setPen(QPen(dotted,1.5,Qt::DotLine));
        p.drawLine(projectionStart,point({maxStep,endValue,m_metric}));
    }
    if (m_hoverX>=area.left() && m_hoverX<=area.right()) {
        QColor cursor(Theme::textMuted()); cursor.setAlphaF(0.65); p.setPen(QPen(cursor,1,Qt::DashLine));
        p.drawLine(QPointF(m_hoverX,area.top()),QPointF(m_hoverX,area.bottom()));
    }
}

void TrainingChart::updateHover() {
    if (!m_hoverLabel) return;
    const auto area=plotRect(); const auto values=samples();
    if (values.isEmpty() || !area.contains(m_hoverPosition) || !isVisible()) {
        m_hoverLabel->hide(); m_hoverX=-1; return;
    }
    const auto [minStep, maxStep] = stepRange(values);
    const double stepSpan = maxStep - minStep;
    const double step=minStep+(m_hoverPosition.x()-area.left())/area.width()*stepSpan;
    const auto nearest=std::min_element(values.begin(),values.end(),[step](const Sample &a,const Sample &b) { return std::abs(a.step-step)<std::abs(b.step-step); });
    m_hoverX=area.left()+(nearest->step-minStep)/stepSpan*area.width();
    QStringList lines{QString("Step %1 · measured").arg(nearest->step,0,'g',6)};
    for (const QString &key : {m_metric,m_metric=="loss"?QString("eval_loss"):QString(),"compare_"+m_metric,m_metric=="loss"?QString("compare_eval_loss"):QString()}) {
        if (key.isEmpty()) continue;
        const Sample *sample=nullptr;
        for (const auto &value : values) if (value.key==key && (!sample || std::abs(value.step-step)<std::abs(sample->step-step))) sample=&value;
        if (!sample) continue;
        const QString metric=key.startsWith("compare_")?key.mid(8):key;
        QString name=metric=="loss"?"Train":metric=="eval_loss"?"Val.":metric=="learning_rate"?"LR":metric=="grad_norm"?"Gradient":"Steps/s";
        if (m_comparison) name=(key.startsWith("compare_")?"B ":"A ")+name;
        QString reading=name+"  "+QString::number(sample->value,'g',6);
        if (sample->step!=nearest->step) reading+="  @"+QString::number(sample->step,'g',6);
        lines << reading;
    }
    m_hoverLabel->setText(lines.join('\n')); m_hoverLabel->adjustSize();
    const int boxWidth=qMin(m_hoverLabel->width(),qMax(1,width()-12));
    const int boxHeight=qMin(m_hoverLabel->height(),qMax(1,height()-12));
    m_hoverLabel->resize(boxWidth,boxHeight);
    int x=qRound(m_hoverPosition.x())+12,y=qRound(m_hoverPosition.y())-boxHeight-10;
    if (x+boxWidth>width()-6) x=qRound(m_hoverPosition.x())-boxWidth-12;
    if (y<6) y=qRound(m_hoverPosition.y())+12;
    m_hoverLabel->move(qBound(6,x,qMax(6,width()-boxWidth-6)),qBound(6,y,qMax(6,height()-boxHeight-6)));
    m_hoverLabel->show(); m_hoverLabel->raise();
}

bool TrainingChart::event(QEvent *event) {
    if (event->type()==QEvent::MouseMove) {
        m_hoverPosition=static_cast<QMouseEvent *>(event)->position(); updateHover(); update();
    }
    if (event->type()==QEvent::Leave) { m_hoverX=-1; m_hoverPosition={-1,-1}; if (m_hoverLabel) m_hoverLabel->hide(); update(); }
    // Values are rendered immediately inside the chart; never open a platform tooltip.
    if (event->type()==QEvent::ToolTip) { event->accept(); return true; }
    return QWidget::event(event);
}
