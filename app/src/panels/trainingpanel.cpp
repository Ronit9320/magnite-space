#include "widgets/settingswindow.h"
#include "linkedlabel.h"
#include "textformat.h"
#include "widgets/spinbox.h"
#include "widgets/tabwidget.h"
#include <QTableWidget>
#include <QStackedWidget>
#include <QResizeEvent>
#include <QBoxLayout>
#include <QDialog>
#include <QStyle>
#include <QHelpEvent>
#include <QToolTip>
#include <QPainter>
#include <QMenu>
#include <QScreen>
#include <QGuiApplication>
#include <QAbstractItemView>
#include <QShortcut>
#include <QApplication>
#include <QClipboard>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QTextDocument>
#include <QTextCursor>
#include <QHeaderView>
#include <QStandardItemModel>
#include <QGridLayout>
#include <QListWidget>
#include <QDateTime>
#include <QFile>
#include <QSaveFile>
#include "widgets/trainingchart.h"
#include <cmath>
#include <algorithm>
#include <QTabWidget>
#include "panels/trainingpanel.h"
#include "modellabels.h"
#include "trainingformat.h"

#include "backend_client.h"
#include "dataset_downloads.h"
#include "panels/datasetimportdialog.h"
#include <QMimeData>
#include <QLocale>
#include <QDragEnterEvent>
#include <QDropEvent>
#include "widgets/surface.h"
#include "widgets/busydots.h"
#include "widgets/edgescrollbar.h"
#include <QStyledItemDelegate>
#include <QAction>
#include "widgets/studiocanvas.h"
#include "theme.h"
#include "trainingduration.h"
#include <QProgressBar>
#include "widgets/progressbar.h"
#include "widgets/utilizationmeter.h"
#include <QSettings>
#include <QSignalBlocker>
#include <QScrollArea>
#include <QScrollBar>

#include "widgets/toggleswitch.h"
#include "widgets/combobox.h"

namespace {
// Buttons left to right at their natural width, wrapping onto another row only when the width runs
// out (narrow columns and large text). Unlike FlowLayout it never stretches items into a grid.
class WrapRowLayout : public QLayout {
public:
    explicit WrapRowLayout(int spacing) : m_spacing(spacing) { setContentsMargins(0, 0, 0, 0); }
    ~WrapRowLayout() override { while (auto *item = takeAt(0)) delete item; }
    void addItem(QLayoutItem *item) override { m_items << item; }
    int count() const override { return int(m_items.size()); }
    QLayoutItem *itemAt(int index) const override { return m_items.value(index); }
    QLayoutItem *takeAt(int index) override { return index >= 0 && index < m_items.size() ? m_items.takeAt(index) : nullptr; }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return arrange(QRect(0, 0, width, 0), true); }
    void setGeometry(const QRect &rect) override { QLayout::setGeometry(rect); arrange(rect, false); }
    QSize sizeHint() const override {
        // One row when there is room.
        int width = 0, height = 0;
        for (auto *item : m_items) {
            if (item->isEmpty()) continue;
            width += (width ? m_spacing : 0) + item->sizeHint().width();
            height = std::max(height, item->sizeHint().height());
        }
        return {width, height};
    }
    QSize minimumSize() const override {
        // The widest single button: anything narrower wraps.
        QSize size;
        for (auto *item : m_items) size = size.expandedTo(item->minimumSize().expandedTo(item->sizeHint()));
        return size;
    }

private:
    int arrange(const QRect &rect, bool testOnly) const {
        int x = rect.x(), y = rect.y(), rowHeight = 0;
        for (auto *item : m_items) {
            if (item->isEmpty()) continue;
            const QSize hint = item->sizeHint();
            if (x > rect.x() && x + hint.width() > rect.right() + 1) {
                x = rect.x();
                y += rowHeight + m_spacing;
                rowHeight = 0;
            }
            if (!testOnly) item->setGeometry(QRect(QPoint(x, y), hint));
            x += hint.width() + m_spacing;
            rowHeight = std::max(rowHeight, hint.height());
        }
        return y + rowHeight - rect.y();
    }
    QList<QLayoutItem *> m_items;
    int m_spacing;
};
} // namespace
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include "widgets/button.h"
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

namespace {
constexpr int kPollMs = 1000;

// One line that never hard-clips: it paints "…" when it runs out of room and shows the full text as a tooltip.
// Eliding at paint time keeps every existing setText() caller unchanged.
class ElidingLabel : public QLabel {
public:
    ElidingLabel(const QString &text, Qt::TextElideMode mode, QWidget *parent) : QLabel(text, parent), m_mode(mode) {
        setTextFormat(Qt::PlainText); setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }
    QSize minimumSizeHint() const override { return {0, QLabel::minimumSizeHint().height()}; }
    bool elided() const { return fontMetrics().horizontalAdvance(text()) > contentsRect().width(); }
protected:
    bool event(QEvent *event) override {
        if (event->type()==QEvent::ToolTip && toolTip().isEmpty() && elided()) {
            QToolTip::showText(static_cast<QHelpEvent *>(event)->globalPos(), text(), this); return true;
        }
        return QLabel::event(event);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        const QRect box=contentsRect();
        style()->drawItemText(&painter, box, QStyle::visualAlignment(layoutDirection(), alignment()), palette(), isEnabled(),
                              fontMetrics().elidedText(text(), m_mode, box.width()), foregroundRole());
    }
private:
    Qt::TextElideMode m_mode;
};

// A stat with no measurement yet shows its "—" placeholder muted, so an empty run does not shout.
void markEmptyReadings(std::initializer_list<QLabel *> readings) {
    for (auto *reading : readings) {
        const bool empty=reading->text()==QStringLiteral("—");
        if (reading->property("empty").toBool()==empty) continue;
        reading->setProperty("empty",empty);
        reading->style()->unpolish(reading); reading->style()->polish(reading);
    }
}

class TrainingLogHighlighter : public QSyntaxHighlighter {
public:
    explicit TrainingLogHighlighter(QTextDocument *document) : QSyntaxHighlighter(document) {}
protected:
    void highlightBlock(const QString &text) override {
        QTextCharFormat time; time.setForeground(QColor(Theme::textMuted())); setFormat(0,8,time);
        const auto level=text.mid(10,9);
        QTextCharFormat severity;
        severity.setForeground(QColor(level.contains("ERROR")?Theme::statusError():level.contains("WARN")?Theme::statusWarning():level.contains("SUCCESS")?Theme::statusSuccess():Theme::textSecondary()));
        severity.setFontWeight(QFont::DemiBold); setFormat(10,9,severity);
    }
};


// Selects a value (an entry's text or data) in a list-only box. With allowCustom, a value
// the list lacks (a model folder, a saved model ID) becomes an entry of its own; otherwise
// the box is left empty. Returns whether the value is now selected.
bool selectValue(QComboBox *combo, const QString &value, bool allowCustom) {
    const auto wanted=value.trimmed();
    int index=wanted.isEmpty()?-1:combo->findText(wanted);
    if (index<0 && !wanted.isEmpty()) index=combo->findData(wanted);
    if (index<0 && allowCustom && !wanted.isEmpty()) {
        combo->addItem(wanted,wanted); index=combo->count()-1;
        combo->setItemData(index,wanted,Qt::ToolTipRole);
    }
    combo->setCurrentIndex(index);
    return index>=0;
}

// After repopulating a box, restore the user's previous choice or fall back to the first entry.
void applyPreservedText(QComboBox *combo, const QString &prev, bool allowCustom) {
    if (!prev.isEmpty()) {
        selectValue(combo, prev, allowCustom);
    } else if (combo->count() > 0) {
        combo->setCurrentIndex(0);
    }
}
// The reason a listed model cannot be trained ("" when it can, or is not in the list).
QString untrainableReason(const QComboBox *combo, const QString &text) {
    const int row = combo->findText(text);
    const auto *items = qobject_cast<const QStandardItemModel *>(combo->model());
    if (row < 0 || !items || items->item(row)->isEnabled()) return {};
    return combo->itemData(row, Qt::ToolTipRole).toString();
}
}  // namespace

TrainingPanel::TrainingPanel(QWidget *parent)
    : BasePanel("Training", parent, true)
{
    setupUi();
    setDatasetDownloads(new DatasetDownloads(this));
}

namespace {
// The runs list: a "Running" / "Finished" heading, then rows with a status dot, the name, the state at the
// right ("42%", "2d", "Failed"), "base · dataset" under it and, for a live run, a thin progress bar.
constexpr int kRunHeadingRole = Qt::UserRole + 1;
constexpr int kRunStateRole = Qt::UserRole + 2;
constexpr int kRunToneRole = Qt::UserRole + 3;   // "live" | "done" | "error" | "stopped"
constexpr int kRunLineRole = Qt::UserRole + 4;
constexpr int kRunProgressRole = Qt::UserRole + 5;   // 0–100 for a live run, -1 otherwise

class RunRowDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    static QFont smallFont(const QFont &base) { QFont font=base; font.setPixelSize(11); return font; }
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        const QFontMetrics title(option.font), small(smallFont(option.font));
        if (index.data(kRunHeadingRole).toBool()) return {0, small.height()+16};
        const bool live=index.data(kRunProgressRole).toInt()>=0;
        return {0, 9+title.height()+4+small.height()+(live?8:0)+9};
    }
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRect row=option.rect.adjusted(4,1,-4,-1);
        const QFont small=smallFont(option.font);
        const QFontMetrics title(option.font), smallMetrics(small);
        if (index.data(kRunHeadingRole).toBool()) {
            QFont heading=small; heading.setWeight(QFont::Medium); heading.setCapitalization(QFont::AllUppercase);
            heading.setLetterSpacing(QFont::AbsoluteSpacing,0.6);
            painter->setFont(heading); painter->setPen(QColor(Theme::textMuted()));
            painter->drawText(row.adjusted(8,0,-8,-4),Qt::AlignLeft|Qt::AlignBottom,index.data(Qt::DisplayRole).toString());
            painter->restore(); return;
        }
        const bool selected=option.state & QStyle::State_Selected, hover=option.state & QStyle::State_MouseOver;
        if (selected || hover) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(selected?Theme::listSelectedFill():Theme::surfaceFillHover()));
            painter->drawRoundedRect(QRectF(row),7,7);
        }
        const QString tone=index.data(kRunToneRole).toString();
        const QColor accent(tone=="live"?Theme::statusSuccess():tone=="error"?Theme::statusError():Theme::textMuted());
        const int left=row.left()+12, right=row.right()-12;
        const int titleTop=row.top()+8;
        const int dotY=titleTop+title.height()/2;
        painter->setPen(Qt::NoPen); painter->setBrush(accent);
        painter->drawEllipse(QPointF(left+3.5,dotY+0.5),3.5,3.5);
        const QString state=index.data(kRunStateRole).toString();
        painter->setFont(small); painter->setPen(accent);
        const int stateWidth=state.isEmpty()?0:smallMetrics.horizontalAdvance(state);
        painter->drawText(QRect(right-stateWidth,titleTop,stateWidth,title.height()),Qt::AlignRight|Qt::AlignVCenter,state);
        const int textLeft=left+15, textRight=right-(stateWidth?stateWidth+8:0);
        painter->setFont(option.font); painter->setPen(QColor(Theme::textPrimary()));
        painter->drawText(QRect(textLeft,titleTop,textRight-textLeft,title.height()),Qt::AlignLeft|Qt::AlignVCenter,
                          title.elidedText(index.data(Qt::DisplayRole).toString(),Qt::ElideRight,textRight-textLeft));
        const int lineTop=titleTop+title.height()+4;
        painter->setFont(small); painter->setPen(QColor(Theme::textMuted()));
        painter->drawText(QRect(textLeft,lineTop,right-textLeft,smallMetrics.height()),Qt::AlignLeft|Qt::AlignVCenter,
                          smallMetrics.elidedText(index.data(kRunLineRole).toString(),Qt::ElideMiddle,right-textLeft));
        const int percent=index.data(kRunProgressRole).toInt();
        if (percent>=0) {
            const QRectF track(textLeft,lineTop+smallMetrics.height()+5,right-textLeft,3);
            painter->setPen(Qt::NoPen); painter->setBrush(QColor(Theme::insetBackground()));
            painter->drawRoundedRect(track,1.5,1.5);
            painter->setBrush(QColor(Theme::statusSuccess()));
            painter->drawRoundedRect(QRectF(track.left(),track.top(),track.width()*qBound(0,percent,100)/100.0,3),1.5,1.5);
        }
        painter->restore();
    }
};

bool isLive(const QJsonObject &job) { return job["status"]=="running" || job["status"]=="queued"; }
}  // namespace

void TrainingPanel::setupUi() {
    setObjectName("trainingPage");
    auto *root=contentLayout(); root->setSpacing(0);
    // Header: the workspace name and its two actions.
    m_header=new QFrame(this); m_header->setObjectName("trainingHeader");
    auto *header=new QHBoxLayout(m_header); header->setContentsMargins(20,10,20,10); header->setSpacing(8);
    m_pageHeading=new QLabel("Training",m_header); m_pageHeading->setObjectName("trainingPageHeading");
    header->addWidget(m_pageHeading); header->addStretch(1);
    m_compareAction=new Button("Compare runs",m_header); m_compareAction->setObjectName("trainingCompareAction");
    m_compareAction->setToolTip("Show two runs' curves and settings side by side");
    connect(m_compareAction,&QPushButton::clicked,this,[this] { showComparison(true); });
    header->addWidget(m_compareAction);
    m_newRunButton=new Button("New run",m_header); m_newRunButton->setObjectName("trainingNewRunButton");
    m_newRunButton->setProperty("primary",true); m_newRunButton->setProperty("themeIcon","plus"); m_newRunButton->setProperty("themeIconTone","accentText");
    m_newRunButton->setIcon(Theme::coloredIcon("plus",QColor(Theme::accentText()),14));
    connect(m_newRunButton,&QPushButton::clicked,this,&TrainingPanel::openRunDialog);
    header->addWidget(m_newRunButton);
    // The empty state hides the header's actions; the header keeps its height so the page heading does not jump.
    for (auto *action : {static_cast<QWidget *>(m_compareAction),static_cast<QWidget *>(m_newRunButton)}) {
        auto policy=action->sizePolicy(); policy.setRetainSizeWhenHidden(true); action->setSizePolicy(policy);
    }
    root->addWidget(m_header);
    // Feedback: start errors, polling trouble, imports. Dismissable.
    m_statusLabel=new QLabel(this); m_statusLabel->setObjectName("statusLabel"); m_statusLabel->setWordWrap(true); m_statusLabel->setTextFormat(Qt::PlainText);
    m_feedbackFrame=new QFrame(this); m_feedbackFrame->setObjectName("trainingFeedback");
    auto *feedbackRow=new QHBoxLayout(m_feedbackFrame); feedbackRow->setContentsMargins(12,6,6,6); feedbackRow->setSpacing(8);
    feedbackRow->addWidget(m_statusLabel,1);
    auto *dismiss=new Button(m_feedbackFrame); dismiss->setObjectName("trainingDismissStatus");
    dismiss->setAccessibleName("Dismiss notification"); dismiss->setToolTip("Dismiss notification"); dismiss->setFlat(true);
    dismiss->setIconSize(QSize(16,16));
    dismiss->setIcon(Theme::coloredIcon("window-close",QColor(Theme::textSecondary()),16));
    feedbackRow->addWidget(dismiss,0,Qt::AlignVCenter); connect(dismiss,&QPushButton::clicked,this,[this] { setStatus({}, {},false); });
    m_feedbackHolder=new QWidget(this); auto *feedbackMargins=new QVBoxLayout(m_feedbackHolder);
    feedbackMargins->setContentsMargins(20,10,20,0); feedbackMargins->addWidget(m_feedbackFrame);
    root->addWidget(m_feedbackHolder); m_feedbackHolder->hide();
    m_loading=new BusyMessage(this); m_loading->setObjectName("trainingLoading");
    auto *loadingRow=new QHBoxLayout(); loadingRow->setContentsMargins(20,20,20,0); loadingRow->addWidget(m_loading); loadingRow->addStretch(1);
    root->addLayout(loadingRow);
    m_emptyState=buildEmptyState(); root->addWidget(m_emptyState,1);
    m_body=new QWidget(this); m_body->setObjectName("trainingBody");
    auto *body=new QHBoxLayout(m_body); body->setContentsMargins(0,0,0,0); body->setSpacing(0);
    body->addWidget(buildRunsColumn());
    m_center=new QStackedWidget(m_body); m_center->setObjectName("trainingCenter");
    m_runScroll=new QScrollArea(m_center); m_runScroll->setObjectName("trainingRunScroll");
    m_runScroll->setWidgetResizable(true); m_runScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_runScroll->viewport()->setAutoFillBackground(false);
    m_runScroll->setWidget(buildRunView());
    m_center->addWidget(m_runScroll);
    m_center->addWidget(buildComparison());
    body->addWidget(m_center,1);
    m_inspectorScroll=new QScrollArea(m_body); m_inspectorScroll->setObjectName("trainingInspectorScroll");
    m_inspectorScroll->setWidgetResizable(true); m_inspectorScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_inspectorScroll->setFixedWidth(260);
    m_inspectorScroll->setWidget(buildInspector());
    body->addWidget(m_inspectorScroll);
    root->addWidget(m_body,1);
    buildRecipeEditors();
    m_pollTimer=new QTimer(this); m_pollTimer->setInterval(kPollMs); connect(m_pollTimer,&QTimer::timeout,this,&TrainingPanel::onPollStatus);
    connect(m_startButton,&QPushButton::clicked,this,&TrainingPanel::onStart); connect(m_stopButton,&QPushButton::clicked,this,&TrainingPanel::onStop);
    m_dialogEstimateTimer=new QTimer(this); m_dialogEstimateTimer->setSingleShot(true); m_dialogEstimateTimer->setInterval(300);
    connect(m_dialogEstimateTimer,&QTimer::timeout,this,&TrainingPanel::requestDialogEstimate);
    m_telemetryTimer=new QTimer(this); m_telemetryTimer->setInterval(3000);
    connect(m_telemetryTimer,&QTimer::timeout,this,[this] { if (isVisible()) refreshTelemetry(); }); m_telemetryTimer->start();
    wireScrolling(this);
    for (auto *page : {static_cast<QAbstractScrollArea *>(m_runScroll),static_cast<QAbstractScrollArea *>(m_inspectorScroll),
                       static_cast<QAbstractScrollArea *>(findChild<QScrollArea *>("trainingCompareView"))})
        EdgeScrollBar::attach(page);
    clearRunView(); updatePageState(); updateResponsiveLayout();
}

QWidget *TrainingPanel::buildEmptyState() {
    auto *empty=new QWidget(this); empty->setObjectName("trainingEmptyState");
    auto *outer=new QVBoxLayout(empty); outer->setContentsMargins(24,24,24,24); outer->addStretch(2);
    auto *title=new QLabel("Train your first adapter",empty); title->setObjectName("trainingEmptyTitle"); title->setAlignment(Qt::AlignCenter);
    auto *text=new QLabel("Teach a model your tone or task with a small LoRA adapter, trained on this computer from your own examples.",empty);
    text->setObjectName("trainingEmptyText"); text->setWordWrap(true); text->setAlignment(Qt::AlignCenter); text->setMaximumWidth(420);
    auto *start=new Button("New run",empty); start->setObjectName("trainingEmptyNewRun"); start->setProperty("primary",true);
    start->setProperty("themeIcon","plus"); start->setProperty("themeIconTone","accentText");
    start->setIcon(Theme::coloredIcon("plus",QColor(Theme::accentText()),14));
    connect(start,&QPushButton::clicked,this,&TrainingPanel::openRunDialog);
    // In a row between stretches, the wrapped text gets its full width and the height that width needs.
    auto *textRow=new QHBoxLayout(); textRow->addStretch(1); textRow->addWidget(text,4); textRow->addStretch(1);
    outer->addWidget(title); outer->addSpacing(8); outer->addLayout(textRow); outer->addSpacing(18);
    outer->addWidget(start,0,Qt::AlignHCenter); outer->addStretch(3);
    return empty;
}

QWidget *TrainingPanel::buildRunsColumn() {
    m_runsColumn=new QFrame(this); m_runsColumn->setObjectName("trainingRunsColumn");
    auto *column=new QVBoxLayout(m_runsColumn); column->setContentsMargins(8,12,8,8); column->setSpacing(6);
    m_runSearch=new QLineEdit(m_runsColumn); m_runSearch->setObjectName("trainingRunSearch");
    m_runSearch->setPlaceholderText("Find a run"); m_runSearch->setAccessibleName("Find a run"); m_runSearch->setClearButtonEnabled(true);
    m_runSearch->addAction(Theme::coloredIcon("search",QColor(Theme::textMuted()),14),QLineEdit::LeadingPosition);
    auto *searchRow=new QHBoxLayout(); searchRow->setContentsMargins(4,0,4,0); searchRow->addWidget(m_runSearch);
    column->addLayout(searchRow);
    connect(m_runSearch,&QLineEdit::textChanged,this,&TrainingPanel::filterRuns);
    m_runs=new QListWidget(m_runsColumn); m_runs->setObjectName("trainingRuns"); m_runs->setAccessibleName("Training runs");
    m_runs->setItemDelegate(new RunRowDelegate(m_runs));
    m_runs->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); m_runs->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_runs->setMouseTracking(true); m_runs->viewport()->setAttribute(Qt::WA_Hover);
    m_runs->setSelectionMode(QAbstractItemView::SingleSelection);
    m_runs->installEventFilter(this);
    connect(m_runs,&QListWidget::currentItemChanged,this,[this](QListWidgetItem *item) {
        if (item && !item->data(Qt::UserRole).toString().isEmpty()) selectRun(item->data(Qt::UserRole).toString());
    });
    connect(m_runs,&QListWidget::itemClicked,this,[this](QListWidgetItem *item) {
        if (item && !item->data(Qt::UserRole).toString().isEmpty()) selectRun(item->data(Qt::UserRole).toString());
    });
    column->addWidget(m_runs,1);
    m_noMatch=new QLabel(m_runsColumn); m_noMatch->setObjectName("trainingRunsNoMatch"); m_noMatch->setWordWrap(true); m_noMatch->hide();
    column->addWidget(m_noMatch); column->addStretch(0);
    return m_runsColumn;
}

QWidget *TrainingPanel::buildRunView() {
    auto label=[](const QString &text,const char *name,QWidget *parent) {
        auto *value=new QLabel(text,parent); value->setObjectName(name); value->setTextFormat(Qt::PlainText); return value;
    };
    m_runView=new QWidget; m_runView->setObjectName("trainingRunView");
    m_runLayout=new QVBoxLayout(m_runView); m_runLayout->setContentsMargins(20,16,20,16); m_runLayout->setSpacing(14);
    // Header: name and status over the run's line; Stop or Use as next run, Try in Chat and the ⋯ menu at the right.
    auto *head=new QHBoxLayout(); head->setSpacing(8);
    auto *identity=new QVBoxLayout(); identity->setSpacing(3);
    auto *nameRow=new QHBoxLayout(); nameRow->setSpacing(10);
    // A long run name wraps (at its hyphens) rather than losing its end at large text sizes.
    m_runName=new QLabel(m_runView); m_runName->setObjectName("trainingRunTitle"); m_runName->setTextFormat(Qt::PlainText);
    m_runName->setWordWrap(true); m_runName->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    nameRow->addWidget(m_runName,1);
    m_badge=label({},"trainingBadge",m_runView); m_badge->setAlignment(Qt::AlignCenter); m_badge->setSizePolicy(QSizePolicy::Maximum,QSizePolicy::Fixed);
    nameRow->addWidget(m_badge,0,Qt::AlignVCenter);
    identity->addLayout(nameRow);
    m_runMeta=new ElidingLabel({},Qt::ElideRight,m_runView); m_runMeta->setObjectName("trainingRunMeta");
    identity->addWidget(m_runMeta);
    head->addLayout(identity,1);
    m_tryAdapter=new Button("Try in Chat",m_runView); m_tryAdapter->setObjectName("trainingTryAdapter"); m_tryAdapter->hide();
    m_tryAdapter->setToolTip("Load this run's adapter on its base model and open Chat.");
    connect(m_tryAdapter,&QPushButton::clicked,this,[this] {
        emit adapterTryRequested(m_tryAdapter->property("adapterId").toString(),m_tryAdapter->property("runName").toString());
    });
    m_stopButton=new Button("Stop",m_runView); m_stopButton->setObjectName("trainingStopRun");
    m_stopButton->setProperty("themeIcon","square"); m_stopButton->setIcon(Theme::coloredIcon("square",QColor(Theme::textSecondary()),13));
    m_stopButton->hide();
    m_reuseButton=new Button("Use as next run",m_runView); m_reuseButton->setObjectName("trainingReuseRun");
    m_reuseButton->setToolTip("Start a new run from this run's settings"); m_reuseButton->hide();
    connect(m_reuseButton,&QPushButton::clicked,this,&TrainingPanel::reuseRun);
    m_runActions=new Button(m_runView); m_runActions->setObjectName("trainingRunActions"); m_runActions->setAccessibleName("Run actions");
    m_runActions->setToolTip("Run actions"); m_runActions->setProperty("themeIcon","ellipsis");
    m_runActions->setIcon(Theme::coloredIcon("ellipsis",QColor(Theme::textSecondary()),16)); m_runActions->setIconSize(QSize(16,16));
    m_runActions->setFixedWidth(36);
    for (auto *action : {m_tryAdapter,m_stopButton,m_reuseButton,m_runActions}) head->addWidget(action,0,Qt::AlignTop);
    m_runLayout->addLayout(head);
    // ⋯: Stop (when the active run can be stopped from here), Export…, Raw job data, Try in Chat.
    m_rawAction=new QAction("Raw job data",this); m_rawAction->setCheckable(true);
    connect(m_rawAction,&QAction::toggled,this,&TrainingPanel::setRawMode);
    m_runMenu=new QMenu(this); m_runMenu->setObjectName("trainingRunMenu");
    connect(m_runMenu,&QMenu::aboutToShow,this,[this] {
        m_runMenu->clear();
        if (canStopActiveRun()) {
            const bool onScreen=m_displayedJob.value("id").toString()==m_jobId;
            connect(m_runMenu->addAction(onScreen?"Stop run":"Stop active run"),&QAction::triggered,this,&TrainingPanel::onStop);
            m_runMenu->addSeparator();
        }
        auto *exportAction=m_runMenu->addAction("Export…"); exportAction->setEnabled(!m_displayedJob.isEmpty());
        connect(exportAction,&QAction::triggered,this,&TrainingPanel::exportRun);
        m_runMenu->addAction(m_rawAction);
        if (m_tryAdapter->isVisible()) connect(m_runMenu->addAction("Try in Chat"),&QAction::triggered,m_tryAdapter,&QPushButton::click);
    });
    connect(m_runActions,&QPushButton::clicked,this,[this] { m_runMenu->exec(m_runActions->mapToGlobal(QPoint(0,m_runActions->height()))); });
    // Four readings in one card.
    auto *statFrame=new QFrame(m_runView); statFrame->setObjectName("trainingStatsFrame"); m_statsFrame=statFrame;
    auto *stats=new QHBoxLayout(statFrame); stats->setContentsMargins(0,0,0,0); stats->setSpacing(0);
    auto reading=[this,label,stats,statFrame](int column,const QString &title,QLabel *&value,const QString &note) {
        auto *metric=new QFrame(statFrame); metric->setObjectName(column==0?"trainingFirstStat":"trainingStat");
        auto *body=new QVBoxLayout(metric); body->setContentsMargins(14,12,14,12); body->setSpacing(2);
        auto *statLabel=label(title,"trainingStatLabel",metric); body->addWidget(statLabel); if (column==3) m_timeLabel=statLabel;
        if (column==0) { m_lossTitle=statLabel; statLabel->setProperty("trainingRole","lossTitle"); }
        value=label("—",column==0?"trainingStatAccent":"trainingStatValue",metric);
        value->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred); body->addWidget(value);
        auto *detail=label(note,"trainingStatNote",metric); detail->setWordWrap(true); m_statNotes.append(detail); body->addWidget(detail);
        body->addStretch(1);
        stats->addWidget(metric,1);
    };
    reading(0,"Latest loss",m_lossReading,{});
    m_lossReading->setProperty("trainingRole","lossReading");
    reading(1,"Validation loss",m_validationReading,{});
    reading(2,"Throughput",m_throughputReading,{});
    reading(3,"Time remaining",m_remainingReading,{});
    m_runLayout->addWidget(statFrame);
    // The chart card: metric tabs, the chart, then the step progress.
    auto *chartCard=new QFrame(m_runView); chartCard->setObjectName("trainingChartCard"); m_chartCard=chartCard;
    auto *chartBody=new QVBoxLayout(chartCard); chartBody->setContentsMargins(14,6,14,12); chartBody->setSpacing(8);
    m_chartTabs=new QWidget(chartCard); m_chartTabs->setObjectName("trainingCharts");
    auto *charts=new QVBoxLayout(m_chartTabs); charts->setContentsMargins(0,0,0,0); charts->setSpacing(6);
    auto *tabsRow=new QHBoxLayout(); tabsRow->setSpacing(12);
    m_metricTabs=new SegmentedTabBar(m_chartTabs); m_metricTabs->setObjectName("trainingMetricTabs"); m_metricTabs->setProperty("underline",true);
    m_metricTabs->setAccessibleName("Training chart metric");
    for (const auto &name : {"Loss","Learning rate","Gradient norm","Throughput"}) m_metricTabs->addTab(name);
    tabsRow->addWidget(m_metricTabs); tabsRow->addStretch(1);
    m_legend=label({},"trainingLegend",m_chartTabs); m_legend->setTextFormat(Qt::RichText); tabsRow->addWidget(m_legend);
    m_smoothing=new ToggleSwitch("Smoothing",m_chartTabs); m_smoothing->setObjectName("trainingSmoothing");
    m_smoothing->setProperty("compact",true); m_smoothing->setChecked(true);
    m_smoothing->setToolTip("Smooth the displayed curve. Tooltips and exported data keep the measured values.");
    tabsRow->addWidget(m_smoothing);
    charts->addLayout(tabsRow);
    m_chartStack=new QStackedWidget(m_chartTabs); m_chartStack->setObjectName("trainingChartStack"); m_chartStack->setMinimumHeight(220);
    m_lossChart=new TrainingChart("loss",m_chartStack); m_lossChart->setObjectName("trainingLossChart");
    m_lrChart=new TrainingChart("learning_rate",m_chartStack); m_gradChart=new TrainingChart("grad_norm",m_chartStack);
    m_throughputChart=new TrainingChart("step_rate",m_chartStack);
    for (auto *chart : {m_lossChart,m_lrChart,m_gradChart,m_throughputChart}) { chart->setSmoothing(true); m_chartStack->addWidget(chart); }
    connect(m_metricTabs,&QTabBar::currentChanged,m_chartStack,&QStackedWidget::setCurrentIndex);
    connect(m_metricTabs,&QTabBar::currentChanged,this,[this] { refreshRunAppearance(); });
    connect(m_smoothing,&QCheckBox::toggled,this,[this](bool enabled) {
        for (auto *chart : {m_lossChart,m_lrChart,m_gradChart,m_throughputChart}) chart->setSmoothing(enabled);
    });
    charts->addWidget(m_chartStack,1);
    chartBody->addWidget(m_chartTabs,1);
    auto *progressRow=new QHBoxLayout(); progressRow->setSpacing(12);
    m_stepLabel=label("Step — / —","trainingMono",chartCard); progressRow->addWidget(m_stepLabel);
    m_progress=new ProgressBar(chartCard); m_progress->setProperty("trainingRole","progress"); m_progress->setRange(0,100); m_progress->setValue(0);
    m_progress->setFixedHeight(4); m_progress->setTextVisible(false); progressRow->addWidget(m_progress,1,Qt::AlignVCenter);
    m_epochLabel=label({},"trainingMicro",chartCard); m_epochLabel->setProperty("trainingRole","epoch"); progressRow->addWidget(m_epochLabel);
    chartBody->addLayout(progressRow);
    m_runLayout->addWidget(chartCard,1);
    m_rawData=new QPlainTextEdit(m_runView); m_rawData->setObjectName("trainingRawData"); m_rawData->setReadOnly(true);
    m_rawData->setMinimumHeight(300); m_rawData->hide(); m_runLayout->addWidget(m_rawData,1);
    m_progressLabel=label("Ready to train","metricValue",m_runView); m_progressLabel->hide();
    // Event log: recorded measurements and events, filterable, following the newest.
    auto *events=new QFrame(m_runView); events->setObjectName("trainingLogCard");
    auto *eventsBody=new QVBoxLayout(events); eventsBody->setContentsMargins(12,8,12,10); eventsBody->setSpacing(6);
    auto *logHeader=new QHBoxLayout(); logHeader->setSpacing(8);
    logHeader->addWidget(label("Event log","trainingCardHeading",events));
    m_logCount=label("0 events","trainingMicro",events); logHeader->addWidget(m_logCount); logHeader->addStretch(1);
    m_logSearch=new QLineEdit(events); m_logSearch->setObjectName("trainingLogSearch"); m_logSearch->setPlaceholderText("Filter events");
    m_logSearch->setAccessibleName("Filter event log"); m_logSearch->setClearButtonEnabled(true); m_logSearch->setMaximumWidth(180);
    logHeader->addWidget(m_logSearch,1);
    m_logFollow=new Button("Follow latest",events); m_logFollow->setObjectName("trainingLogFollow"); m_logFollow->setCheckable(true); m_logFollow->setChecked(true);
    m_logFollow->setToolTip("Keep new events in view. Scrolling up pauses following."); logHeader->addWidget(m_logFollow);
    m_logCopy=new Button("Copy",events); m_logCopy->setObjectName("trainingLogCopy"); m_logCopy->setAccessibleName("Copy visible event log");
    logHeader->addWidget(m_logCopy); eventsBody->addLayout(logHeader);
    m_log=new QPlainTextEdit(events); m_log->setObjectName("trainingEventLog"); m_log->setAccessibleName("Events for the selected run");
    m_log->setReadOnly(true); m_log->setMaximumBlockCount(2000); m_log->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_log->setPlaceholderText("Events will appear when this run starts."); m_log->setFixedHeight(120); eventsBody->addWidget(m_log);
    new TrainingLogHighlighter(m_log->document());
    // Marked now: a size query while the page is built polishes it, and a polished area would get a floating bar.
    m_log->setProperty("transientScroll",true);
    m_log->setFrameShape(QFrame::NoFrame);   // the card is the frame; the log's own border is transparent anyway
    connect(m_logSearch,&QLineEdit::textChanged,this,[this] { renderEventLog(); });
    connect(m_logCopy,&QPushButton::clicked,this,[this] { QApplication::clipboard()->setText(m_log->toPlainText()); });
    connect(m_logFollow,&QPushButton::toggled,this,[this](bool follow) { if (follow) m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum()); });
    connect(m_log->verticalScrollBar(),&QScrollBar::valueChanged,this,[this](int value) {
        if (!m_renderingLog && value<m_previousLogScroll && value<m_log->verticalScrollBar()->maximum()) m_logFollow->setChecked(false);
        m_previousLogScroll=value;
    });
    m_runLayout->addWidget(events);
    return m_runView;
}

QWidget *TrainingPanel::buildInspector() {
    m_inspector=new QWidget; m_inspector->setObjectName("trainingInspector");
    m_inspectorLayout=new QVBoxLayout(m_inspector); m_inspectorLayout->setContentsMargins(16,16,16,16); m_inspectorLayout->setSpacing(0);
    auto heading=[this](const QString &text) {
        auto *value=new QLabel(text,m_inspector); value->setObjectName("trainingInspectorHeading"); return value;
    };
    auto row=[this](const QString &key,const QString &name,bool elide) {
        auto *line=new QFrame(m_inspector); line->setObjectName("trainingInspectorRow");
        auto *layout=new QHBoxLayout(line); layout->setContentsMargins(0,6,0,6); layout->setSpacing(10);
        auto *title=new QLabel(name,line); title->setObjectName("trainingInspectorKey"); layout->addWidget(title);
        QLabel *value=elide ? static_cast<QLabel *>(new ElidingLabel("—",Qt::ElideMiddle,line)) : new QLabel("—",line);
        value->setObjectName("trainingInspectorValue"); value->setTextFormat(Qt::PlainText); value->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
        if (elide) value->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        layout->addWidget(value,1); m_configValues[key]=value; m_inspectorLayout->addWidget(line);
    };
    m_inspectorLayout->addWidget(heading("Configuration")); m_inspectorLayout->addSpacing(4);
    row("model","Base model",true); row("dataset","Dataset",true); row("method","Method",false);
    row("rank","Rank / alpha",false); row("lr","Learning rate",false); row("epochs","Epochs · batch",false);
    row("sequence","Max sequence length",false); row("validation","Validation holdout",false);
    m_inspectorLayout->addSpacing(18);
    m_computeCard=new QWidget(m_inspector); m_computeCard->setObjectName("trainingComputeCard");
    auto *compute=new QVBoxLayout(m_computeCard); compute->setContentsMargins(0,0,0,0); compute->setSpacing(6);
    auto *computeTitle=heading("This computer"); computeTitle->setParent(m_computeCard); compute->addWidget(computeTitle);
    auto text=[this](const QString &value,const char *name) {
        auto *label=new QLabel(value,m_computeCard); label->setObjectName(name); label->setTextFormat(Qt::PlainText); return label;
    };
    m_computeValues["device"]=text("Reading device telemetry…","trainingDeviceName"); m_computeValues["device"]->setWordWrap(true);
    compute->addWidget(m_computeValues["device"]);
    m_computeValues["capacity"]=text({},"trainingMicro"); compute->addWidget(m_computeValues["capacity"]);
    auto readingRow=[this,compute,text](const QString &title,const QString &key) {
        auto *line=new QHBoxLayout(); auto *name=text(title,"trainingMicro"); m_computeValues[key+"Title"]=name; line->addWidget(name); line->addStretch(1);
        auto *value=text("—","trainingInspectorValue"); m_computeValues[key]=value; line->addWidget(value); compute->addSpacing(4); compute->addLayout(line);
    };
    readingRow("GPU utilization","utilization");
    m_utilization=new UtilizationMeter(24,3,m_computeCard); compute->addWidget(m_utilization);
    readingRow("Memory","memory");
    m_deviceMemory=new ProgressBar(m_computeCard); m_deviceMemory->setObjectName("trainingDeviceMemory"); m_deviceMemory->setRange(0,100);
    m_deviceMemory->setTextVisible(false); m_deviceMemory->setFixedHeight(4); compute->addWidget(m_deviceMemory);
    auto *thermal=new QFrame(m_computeCard); thermal->setObjectName("trainingThermal");
    auto *thermalRow=new QVBoxLayout(thermal); thermalRow->setContentsMargins(0,8,0,0); thermalRow->setSpacing(4);
    m_computeValues["temperature"]=text("Temperature   —","trainingMicro"); m_computeValues["power"]=text("Power   —","trainingMicro");
    m_computeValues["temperature"]->setParent(thermal); m_computeValues["power"]->setParent(thermal);
    thermalRow->addWidget(m_computeValues["temperature"]); thermalRow->addWidget(m_computeValues["power"]);
    compute->addWidget(thermal); thermal->hide();
    m_inspectorLayout->addWidget(m_computeCard);
    m_inspectorLayout->addStretch(1);
    return m_inspector;
}

QWidget *TrainingPanel::buildComparison() {
    auto *scroll=new QScrollArea(this); scroll->setObjectName("trainingCompareView");
    scroll->setWidgetResizable(true); scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); scroll->viewport()->setAutoFillBackground(false);
    m_comparisonPanel=new QWidget; m_comparisonPanel->setObjectName("trainingComparePage");
    auto *page=new QVBoxLayout(m_comparisonPanel); page->setContentsMargins(20,16,20,16); page->setSpacing(12);
    auto *head=new QHBoxLayout(); head->setSpacing(10);
    auto *back=new Button("‹ Back to run",m_comparisonPanel); back->setObjectName("trainingCompareClose"); back->setFlat(true);
    connect(back,&QPushButton::clicked,this,[this] { showComparison(false); });
    head->addWidget(back);
    auto *title=new QLabel("Compare runs",m_comparisonPanel); title->setObjectName("trainingCompareTitle");
    head->addWidget(title); head->addStretch(1);
    page->addLayout(head);
    auto *selectors=new QHBoxLayout(); selectors->setSpacing(10);
    m_compareA=new ComboBox(m_comparisonPanel); m_compareA->setObjectName("compareRunA");
    m_compareB=new ComboBox(m_comparisonPanel); m_compareB->setObjectName("compareRunB");
    for (auto *combo : {m_compareA,m_compareB}) {
        combo->setMinimumContentsLength(8);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); combo->setProperty("fitPopupToRows",true);
        selectors->addWidget(combo,1);
        connect(combo,&QComboBox::currentIndexChanged,this,&TrainingPanel::updateComparison);
    }
    m_compareA->setAccessibleName("Run A, orange"); m_compareB->setAccessibleName("Baseline, blue");
    // Each run remembers the baseline it was last compared with; a run without one starts unchosen.
    connect(m_compareA,&QComboBox::currentIndexChanged,this,[this] {
        const auto saved=QSettings().value("training/baselines/"+m_compareA->currentData().toString()).toString();
        const QSignalBlocker blocker(m_compareB); m_compareB->setCurrentIndex(qMax(0,saved.isEmpty()?0:m_compareB->findData(saved)));
        updateComparison();
    });
    // Restores and list refreshes block B's signals, so a change here is the user's choice.
    connect(m_compareB,&QComboBox::currentIndexChanged,this,[this] {
        const auto run=m_compareA->currentData().toString(), baseline=m_compareB->currentData().toString();
        if (run.isEmpty() || run==baseline) return;
        if (baseline.isEmpty()) QSettings().remove("training/baselines/"+run);
        else QSettings().setValue("training/baselines/"+run,baseline);
    });
    page->addLayout(selectors);
    m_compareSummary=new QLabel(m_comparisonPanel); m_compareSummary->setObjectName("trainingComparisonSummary"); m_compareSummary->setWordWrap(true);
    m_compareSummary->setTextFormat(Qt::PlainText); page->addWidget(m_compareSummary);
    m_comparisonHint=new QLabel("Choose two runs to compare measured results and settings.",m_comparisonPanel);
    m_comparisonHint->setWordWrap(true); m_comparisonHint->setObjectName("cardMeta"); page->addWidget(m_comparisonHint);
    auto *comparisonCharts=new QGridLayout(); comparisonCharts->setSpacing(10);
    auto comparisonChart=[this,comparisonCharts](int column,const QString &title,const QString &metric) {
        auto *card=new QFrame(m_comparisonPanel); card->setObjectName("trainingChartCard");
        auto *body=new QVBoxLayout(card); body->setContentsMargins(12,10,12,10); body->setSpacing(6);
        auto *heading=new QLabel(title,card); heading->setObjectName("trainingCardHeading"); body->addWidget(heading);
        auto *chart=new TrainingChart(metric,card); chart->setMinimumHeight(170); body->addWidget(chart,1);
        // Loss spans the top; the two smaller signals share the row under it, so the view fits a narrow window.
        if (column==0) comparisonCharts->addWidget(card,0,0,1,2); else comparisonCharts->addWidget(card,1,column-1);
        comparisonCharts->setColumnStretch(column==0?0:column-1,1); return chart;
    };
    m_compareLoss=comparisonChart(0,"Loss","loss"); m_compareLoss->setObjectName("comparisonLossChart");
    m_compareRate=comparisonChart(1,"Learning rate","learning_rate");
    m_compareGradient=comparisonChart(2,"Gradient norm","grad_norm");
    page->addLayout(comparisonCharts);
    m_comparisonTable=new QTableWidget(m_comparisonPanel); m_comparisonTable->setObjectName("trainingComparison");
    m_comparisonTable->setColumnCount(3);
    m_comparisonTable->setHorizontalHeaderLabels({"Measurement / setting","Run A","Run B"});
    m_comparisonTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_comparisonTable->verticalHeader()->hide();
    m_comparisonTable->setEditTriggers(QAbstractItemView::NoEditTriggers); m_comparisonTable->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_comparisonTable->setWordWrap(true); m_comparisonTable->setMinimumHeight(300);
    m_comparisonTable->setAccessibleName("Run measurements and configuration comparison");
    page->addWidget(m_comparisonTable,1);
    scroll->setWidget(m_comparisonPanel);
    return scroll;
}

void TrainingPanel::buildRecipeEditors() {
    // The next run's recipe lives in these editors (saved with the panel, copied into the run dialog); none is on the page.
    m_recipeHolder=new QWidget(this); m_recipeHolder->setObjectName("trainingRecipeEditors"); m_recipeHolder->hide();
    auto *holder=new QVBoxLayout(m_recipeHolder);
    m_runDialog=new SettingsDetailDialog(this); m_runDialog->setObjectName("trainingRunDialog"); m_runDialog->setWindowTitle("Configure your next run");
    m_runDialog->setModal(true); m_runDialog->resize(700,700);
    // A dropped dataset file opens its import.
    m_runDialog->setAcceptDrops(true); m_runDialog->installEventFilter(this);
    m_dialogLayout=new QVBoxLayout(m_runDialog); m_dialogLayout->setContentsMargins(12,12,12,12);
    connect(m_runDialog,&QDialog::finished,this,&TrainingPanel::closeRunDialog);
    m_startButton=new Button("Start Training",m_recipeHolder); m_startButton->setObjectName("primaryBtn");
    m_modelCombo=new ComboBox(m_recipeHolder); m_modelCombo->setObjectName("trainingBaseModel"); m_modelCombo->setAccessibleName("Base model");
    m_modelCombo->setPlaceholderText("Choose a model"); m_modelCombo->setProperty("fitPopupToRows",true);
    m_modelCombo->setToolTip("Training needs original Transformers weights; GGUF is for inference.");
    m_datasetCombo=new ComboBox(m_recipeHolder); m_datasetCombo->setObjectName("trainingDataset"); m_datasetCombo->setAccessibleName("Dataset");
    m_datasetCombo->setPlaceholderText("Choose an imported dataset"); m_datasetCombo->setProperty("fitPopupToRows",true);
    m_adapterNameEdit=new QLineEdit(m_recipeHolder); m_adapterNameEdit->setPlaceholderText("Auto-named when empty");
    m_validationSpin=new DoubleSpinBox(m_recipeHolder);
    m_validationSpin->setRange(0,50); m_validationSpin->setDecimals(0); m_validationSpin->setSingleStep(5); m_validationSpin->setSuffix("%");
    m_validationSpin->setToolTip("Hold out this fraction of rows and measure validation loss after each epoch. 0% disables validation.");
    m_loadPreset=new Button("Load preset…",m_recipeHolder);
    for (QWidget *editor : {static_cast<QWidget *>(m_startButton),static_cast<QWidget *>(m_modelCombo),static_cast<QWidget *>(m_datasetCombo),
                            static_cast<QWidget *>(m_adapterNameEdit),static_cast<QWidget *>(m_validationSpin),static_cast<QWidget *>(m_loadPreset)})
        holder->addWidget(editor);
    setupHyperparameters(m_recipeHolder);
    holder->addWidget(m_hyperBox);
    connect(m_datasetCombo,&QComboBox::activated,this,[this] { m_wantedDataset.clear(); });
}

void TrainingPanel::showComparison(bool open) {
    if (!m_center) return;
    const bool wasOpen=m_center->currentIndex()==1;
    m_center->setCurrentIndex(open?1:0);
    // The comparison is about two runs, not the selected one: it takes the inspector's width.
    if (m_inspectorScroll->widget()==m_inspector) m_inspectorScroll->setVisible(!open);
    m_compareAction->setProperty("active",open);
    if (open && !wasOpen && m_compareA->currentIndex()<=0) followDisplayedRunInComparison();
    if (open) updateComparison();
}

void TrainingPanel::updatePageState() {
    if (!m_body) return;
    const bool starting=m_startButton && !m_startButton->isEnabled();
    const bool hasRuns=!m_jobs.isEmpty() || !m_jobId.isEmpty() || starting;
    const bool loading=!m_jobsKnown && !hasRuns;
    const bool empty=m_jobsKnown && !hasRuns;
    if (loading) m_loading->start("Loading training runs…"); else m_loading->stop();
    m_emptyState->setVisible(empty);
    m_body->setVisible(hasRuns);
    m_compareAction->setVisible(hasRuns); m_newRunButton->setVisible(hasRuns);
    m_compareAction->setEnabled(m_jobs.size()>=2);
}

void TrainingPanel::updateResponsiveLayout() {
    if (!m_runsColumn || !m_inspector) return;
    const bool wide=width()>=1060;
    m_runsColumn->setFixedWidth(wide?280:220);
    if (wide==m_wideLayout && (wide ? m_inspectorScroll->widget()==m_inspector : m_runLayout->indexOf(m_inspector)>=0)) return;
    m_wideLayout=wide;
    if (wide) {
        m_runLayout->removeWidget(m_inspector);
        m_inspector->setProperty("inline",false);
        m_inspectorScroll->setWidget(m_inspector); m_inspectorScroll->setVisible(m_center->currentIndex()==0);
    } else {
        m_inspectorScroll->takeWidget(); m_inspectorScroll->hide();
        m_inspector->setProperty("inline",true);
        m_inspector->setParent(m_runView); m_runLayout->addWidget(m_inspector); m_inspector->show();
    }
    m_inspector->style()->unpolish(m_inspector); m_inspector->style()->polish(m_inspector);
}

void TrainingPanel::clearRunView() {
    m_displayedJob={};
    m_runName->setText({}); m_runMeta->clear(); m_runMeta->setToolTip({}); m_badge->clear(); applyStatusTone(m_badge,{});
    m_timeLabel->setText("Time remaining"); m_lossTitle->setText(TrainingFormat::lossLabel("running"));
    for (auto *note : m_statNotes) note->clear();
    setLossTrend({});
    for (auto *reading : {m_lossReading,m_validationReading,m_throughputReading,m_remainingReading}) reading->setText("—");
    markEmptyReadings({m_lossReading,m_validationReading,m_throughputReading,m_remainingReading});
    m_stepLabel->setText("Step — / —"); m_epochLabel->clear(); m_progress->setValue(0);
    for (auto *chart : {m_lossChart,m_lrChart,m_gradChart,m_throughputChart}) chart->setHistory({});
    for (auto *value : m_configValues) { value->setText("—"); value->setToolTip({}); }
    m_rawData->clear(); m_tryAdapter->hide();
    updateRunActions(); renderEventLog();
}

void TrainingPanel::updateRunActions() {
    const auto status=m_displayedJob.value("status").toString();
    const bool onScreen=!m_jobId.isEmpty() && m_displayedJob.value("id").toString()==m_jobId;
    const bool live=status=="running" || status=="queued";
    const bool stopping=m_cancelPending && onScreen && live;
    const bool stoppable=onScreen && live && !m_cancelPending && m_client && m_client->isReady();
    m_stopButton->setText(stopping?"Stopping…":"Stop");
    m_stopButton->setEnabled(stoppable);
    m_stopButton->setVisible(stoppable || stopping);
    const bool finished=!m_displayedJob.isEmpty() && !live;
    m_reuseButton->setVisible(finished); m_reuseButton->setEnabled(finished);
    m_runActions->setVisible(!m_displayedJob.isEmpty());
}

void TrainingPanel::exportRun() {
    if (m_displayedJob.isEmpty()) return;
    const auto path=QFileDialog::getSaveFileName(this,"Export training run",QString(),"JSON (*.json)");
    if (path.isEmpty()) return;
    QSaveFile file(path); const auto data=QJsonDocument(m_displayedJob).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(data)!=data.size() || !file.commit()) setStatus("Could not export the training run.","error");
    else setStatus("Run measurements and configuration exported.","ok");
}

void TrainingPanel::setRawMode(bool raw) {
    m_rawMode=raw;
    if (m_rawAction->isChecked()!=raw) { const QSignalBlocker blocker(m_rawAction); m_rawAction->setChecked(raw); }
    m_chartCard->setVisible(!raw); m_rawData->setVisible(raw);
}

void TrainingPanel::showRun(const QString &id) {
    if (id.isEmpty()) return;
    m_requestedRun=id; showComparison(false);
    for (const auto &value : m_jobs) if (value.toObject()["id"].toString()==id) { selectRun(id); return; }
    m_pendingRun=id;
    if (m_client && m_client->isReady()) refreshJobs();
}

QList<RecentItem> TrainingPanel::recentRuns() const {
    QList<RecentItem> items;
    const auto now=QDateTime::currentDateTimeUtc();
    int finished=0;
    for (const auto &value : m_jobs) {
        const auto job=value.toObject();
        const bool live=isLive(job);
        QDateTime when=QDateTime::fromString(job["finished_at"].toString(),Qt::ISODate);
        if (!when.isValid()) when=QDateTime::fromString(job["started_at"].toString(),Qt::ISODate);
        if (!when.isValid()) when=QDateTime::fromString(job["created_at"].toString(),Qt::ISODate);
        if (live) when=now;
        if (!live && (!when.isValid() || when.daysTo(now)>14 || finished>=5)) continue;
        if (!live) ++finished;
        const int percent=TrainingFormat::progressPercent(job["current_step"].toInt(),job["total_steps"].toInt(),job["progress"].toDouble(),job["status"].toString());
        items.append({job["id"].toString(),"run",job["name"].toString("Training run"),live?QString("%1%").arg(percent):QString(),live,when});
    }
    return items;
}

void TrainingPanel::refreshRunList() {
    const int scroll=m_runs->verticalScrollBar()->value();
    const QSignalBlocker blocker(m_runs);
    m_runs->clear();
    auto number=[](QJsonValue v) { return v.isDouble() && std::isfinite(v.toDouble()) ? QString::number(v.toDouble(),'f',3) : QString("—"); };
    const auto now=QDateTime::currentDateTimeUtc();
    for (const bool liveGroup : {true,false}) {
        bool headed=false;
        for (const auto &value : m_jobs) {
            const auto job=value.toObject();
            if (isLive(job)!=liveGroup) continue;
            if (!headed) {
                auto *heading=new QListWidgetItem(liveGroup?"Running":"Finished",m_runs);
                heading->setData(kRunHeadingRole,true); heading->setFlags(Qt::NoItemFlags);
                headed=true;
            }
            const auto id=job["id"].toString(), status=job["status"].toString();
            const QString result=status=="done"?"Completed":status=="running"?"Training":status=="queued"?"Queued":status=="cancelled"?"Stopped":"Failed";
            const auto model=modelName(job["base_model"].toString()), dataset=datasetName(job["dataset_id"].toString());
            const int percent=TrainingFormat::progressPercent(job["current_step"].toInt(),job["total_steps"].toInt(),job["progress"].toDouble(),status);
            QString state;
            if (status=="running") state=QString("%1%").arg(percent);
            else if (status=="queued") state="Queued";
            else if (status=="error") state="Failed";
            else if (status=="cancelled") state="Stopped";
            else {
                QDateTime when=QDateTime::fromString(job["finished_at"].toString(),Qt::ISODate);
                if (!when.isValid()) when=QDateTime::fromString(job["created_at"].toString(),Qt::ISODate);
                state=ChatHistoryList::relativeAge(when,now);
            }
            const auto lastLoss=TrainingFormat::latestLoss(job["history"].toArray());
            auto *item=new QListWidgetItem(job["name"].toString("Training run"),m_runs);
            item->setData(Qt::UserRole,id);
            item->setData(kRunStateRole,state);
            item->setData(kRunToneRole,status=="running" || status=="queued"?"live":status=="error"?"error":status=="cancelled"?"stopped":"done");
            item->setData(kRunLineRole,model+" · "+dataset);
            item->setData(kRunProgressRole,status=="running"?percent:-1);
            item->setData(Qt::AccessibleTextRole,job["name"].toString()+", "+model+", "+dataset+", "+result);
            item->setToolTip(job["name"].toString()+"\n"+model+" · "+dataset+" · "+result+"\n"+TrainingFormat::lossLabel(status)+" "+number(lastLoss?QJsonValue(*lastLoss):QJsonValue())+
                             "\n"+job["base_model"].toString());
            if (id==m_selectedRunId) m_runs->setCurrentItem(item);
        }
    }
    m_runs->verticalScrollBar()->setValue(scroll);
    filterRuns();
    // Recents shows the runs too; tell it only when what it shows changed.
    QStringList signature;
    for (const auto &item : recentRuns()) signature << item.id+'|'+item.title+'|'+item.meta+'|'+item.updated.toString(Qt::ISODate);
    if (signature.join('\n')!=m_lastRecents) { m_lastRecents=signature.join('\n'); emit runsChanged(); }
}

void TrainingPanel::filterRuns() {
    const auto query=m_runSearch->text().trimmed();
    int visible=0;
    // A heading shows only when a run under it does.
    QListWidgetItem *heading=nullptr; int underHeading=0;
    auto closeHeading=[&] { if (heading) heading->setHidden(underHeading==0); };
    for (int i=0;i<m_runs->count();++i) {
        auto *item=m_runs->item(i);
        if (item->data(kRunHeadingRole).toBool()) { closeHeading(); heading=item; underHeading=0; continue; }
        const bool hidden=!query.isEmpty() && !item->data(Qt::AccessibleTextRole).toString().contains(query,Qt::CaseInsensitive);
        item->setHidden(hidden); if (!hidden) { ++visible; ++underHeading; }
    }
    closeHeading();
    m_noMatch->setText(QString("No runs match “%1”.").arg(query));
    m_noMatch->setVisible(visible==0 && !query.isEmpty());
    m_runs->setVisible(visible>0 || query.isEmpty());
}

void TrainingPanel::selectRun(const QString &id) {
    for (const auto &value : m_jobs) if (value.toObject()["id"].toString()==id) {
        m_selectedRunId=id; renderJob(value.toObject());
        const QSignalBlocker blocker(m_runs);
        for (int i=0;i<m_runs->count();++i) if (m_runs->item(i)->data(Qt::UserRole).toString()==id) { m_runs->setCurrentRow(i); break; }
        // An open comparison follows the run picked in the list, with that run's remembered baseline (or none).
        if (m_center->currentIndex()==1) followDisplayedRunInComparison();
        updateComparison(); return;
    }
}

void TrainingPanel::setupHyperparameters(QWidget *parent) {
    auto *card=Surface::card(parent,"Training settings");
    m_hyperBox=card->parentWidget();
    auto *grid = new QGridLayout();
    card->addLayout(grid);
    grid->setHorizontalSpacing(8);
    auto field = [grid](int row,int col,const QString &title,QWidget *editor) {
        auto *label=new QLabel(title,editor->parentWidget()); label->setObjectName("cardMeta");
        label->setBuddy(editor); editor->setAccessibleName(title);
        grid->addWidget(label,row*2,col); grid->addWidget(editor,row*2+1,col);
        grid->setColumnStretch(col,1);
        editor->setMinimumWidth(0);
        editor->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    };
    m_rankSpin=new SpinBox(m_hyperBox); m_rankSpin->setRange(1,512); m_rankSpin->setValue(8);
    m_alphaSpin=new SpinBox(m_hyperBox); m_alphaSpin->setRange(1,1024); m_alphaSpin->setValue(16);
    m_dropoutSpin=new DoubleSpinBox(m_hyperBox); m_dropoutSpin->setRange(0,0.99);
    m_dropoutSpin->setDecimals(2); m_dropoutSpin->setSingleStep(0.01); m_dropoutSpin->setValue(0.05);
    field(0,0,"Rank",m_rankSpin); field(0,1,"Alpha",m_alphaSpin); field(0,2,"Dropout",m_dropoutSpin);
    m_epochsSpin=new SpinBox(m_hyperBox); m_epochsSpin->setRange(1,100); m_epochsSpin->setValue(3);
    m_lrSpin=new DoubleSpinBox(m_hyperBox); m_lrSpin->setRange(0.000001,1);
    m_lrSpin->setDecimals(6); m_lrSpin->setSingleStep(0.00001); m_lrSpin->setValue(0.0002);
    m_batchSpin=new SpinBox(m_hyperBox); m_batchSpin->setRange(1,128); m_batchSpin->setValue(1);
    field(1,0,"Epochs",m_epochsSpin); field(1,1,"Learning rate",m_lrSpin); field(1,2,"Batch size",m_batchSpin);
    m_targetModules=new ComboBox(m_hyperBox);
    m_targetModules->setMinimumContentsLength(5);
    m_targetModules->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_targetModules->addItems({"q_proj,v_proj","q_proj,k_proj,v_proj,o_proj","all-linear"});
    m_maxLengthSpin=new SpinBox(m_hyperBox); m_maxLengthSpin->setRange(8,8192); m_maxLengthSpin->setValue(512);
    m_warmupSpin=new DoubleSpinBox(m_hyperBox); m_warmupSpin->setRange(0,1);
    m_warmupSpin->setDecimals(2); m_warmupSpin->setSingleStep(0.01); m_warmupSpin->setValue(0.03);
    field(2,0,"Target modules",m_targetModules); field(2,1,"Max sequence length",m_maxLengthSpin); field(2,2,"Warmup ratio",m_warmupSpin);
    m_quantCombo=new ComboBox(m_hyperBox);
    m_quantCombo->addItems({"None","4-bit (NF4)","8-bit (bitsandbytes)"});
    m_quantCombo->setAccessibleName("Quantization");
    auto *method=new ComboBox(m_hyperBox); method->setObjectName("trainingMethod");
    method->setAccessibleName("Training method");
    method->addItems({"LoRA","QLoRA","Full fine-tuning · not available"});
    method->setProperty("fitPopupToRows",true);
    auto *methods=qobject_cast<QStandardItemModel *>(method->model());
    methods->item(2)->setEnabled(false);
    methods->item(2)->setToolTip("Full fine-tuning is not implemented in the training engine.");
    field(3,0,"Training method",method);
    field(3,1,"Weight precision",m_quantCombo);
    m_qloraCheck=new ToggleSwitch("Use 4-bit QLoRA",m_hyperBox);
    m_qloraCheck->setChecked(false);
    m_qloraCheck->hide(); // Retains compatibility with existing saved presets.
    connect(method,&QComboBox::currentIndexChanged,this,[this](int index) {
        m_qloraCheck->setChecked(index==1);
        if (index==1 && quantizationCode()=="none") m_quantCombo->setCurrentIndex(1);
    });
    connect(m_quantCombo,&QComboBox::currentIndexChanged,this,[this,method] {
        const QSignalBlocker blocker(method);
        method->setCurrentIndex(quantizationCode()=="none" ? 0 : 1);
    });
    connect(m_qloraCheck,&QCheckBox::toggled,this,&TrainingPanel::onQuantizationToggled);
    onQuantizationToggled();
}

void TrainingPanel::setBackendClient(BackendClient *client) {
    m_client = client;
    if (m_datasetDownloads) m_datasetDownloads->setBackendClient(client);
    if (client && client->isReady()) {
        setStatus({});
        refreshOptions();
    } else {
        setStatus("Backend not connected.","warn");
    }
}

void TrainingPanel::refreshOptions() {
    refreshModels();
    refreshDatasets();
    refreshCapabilities();
    refreshJobs();
    refreshTelemetry();
}

void TrainingPanel::refreshCapabilities() {
    if (!m_client || !m_client->isReady()) return;
    m_client->get("/training/capabilities", [this](int status, const QJsonDocument &doc) {
        if (status != 200 || !doc.isObject()) return;   // older backend: keep every option
        m_quantizationAvailable = doc.object()["quantization"].toBool(true);
        m_quantizationDetail = doc.object()["quantization_detail"].toString();
        applyQuantizationAvailability();
    });
}

// Also overrides a saved 4-bit choice, so existing settings cannot start a job
// the backend would refuse.
void TrainingPanel::applyQuantizationAvailability() {
    auto *method=findChild<QComboBox *>("trainingMethod");
    if (method) {
        auto *items=qobject_cast<QStandardItemModel *>(method->model());
        items->item(1)->setEnabled(m_quantizationAvailable);
        items->item(1)->setToolTip(m_quantizationDetail);
        // Like the Full fine-tuning row, the reason is in the row itself; the tooltip has the details.
#ifdef Q_OS_MACOS
        const QString unavailable="QLoRA · not available on Mac";
#else
        const QString unavailable="QLoRA · not available here";
#endif
        items->item(1)->setText(m_quantizationAvailable?"QLoRA":unavailable);
    }
    if (m_quantizationAvailable) {
        m_qloraCheck->setEnabled(true);
        m_qloraCheck->setToolTip("Uses 4-bit NF4 weights. Turn off to choose another precision in Hyperparameters.");
        m_quantCombo->setToolTip(QString());
        return;
    }
    m_qloraCheck->setChecked(false);
    m_qloraCheck->setEnabled(false);
    m_qloraCheck->setToolTip(m_quantizationDetail);
    m_quantCombo->setCurrentIndex(m_quantCombo->findText("None"));
    m_quantCombo->setEnabled(false);
    m_quantCombo->setToolTip(m_quantizationDetail);
}

void TrainingPanel::refreshModels() {
    if (!m_client || !m_client->isReady()) return;
    m_client->get("/models", [this](int status, const QJsonDocument &doc) {
        if (status != 200 || !doc.isArray()) { setStatus("Could not refresh the model list. Your current selection is preserved.","warn",false); return; }
        const auto prev=m_modelCombo->currentText();
        auto *draft=m_configuring?qobject_cast<QComboBox *>(m_dialogEditors.value("baseModel")):nullptr;
        const auto draftText=draft?draft->currentText():QString();
        m_models = doc.array();
        m_modelCombo->blockSignals(true);
        m_modelCombo->clear();
        // Trainable models first; embedding and GGUF models stay visible but cannot be picked,
        // with the backend's reason, so nobody starts a run that cannot work.
        const auto entries=ModelLabels::entries(doc.array());
        for (const bool trainable : {true,false}) {
            for (const auto &entry : entries) {
                if (entry.model.value("trainable").toBool(true)!=trainable) continue;
                m_modelCombo->addItem(trainable?entry.label:entry.label+" — not trainable", entry.model.value("id").toString());
                const int row=m_modelCombo->count()-1;
                m_modelCombo->setItemData(row,trainable?entry.model.value("ref").toString():entry.model.value("trainable_reason").toString(),Qt::ToolTipRole);
                if (!trainable)
                    if (auto *items=qobject_cast<QStandardItemModel *>(m_modelCombo->model())) items->item(row)->setEnabled(false);
            }
        }
        m_modelCombo->blockSignals(false);
        applyPreservedText(m_modelCombo, prev, true);
        if (draft) selectValue(draft, draftText, true);
        // Runs listed before the model list arrived show their names now.
        refreshRunList(); updateComparison();
        if (!m_displayedJob.value("id").toString().isEmpty()) renderJob(m_displayedJob);
    });
}

QString TrainingPanel::modelName(const QString &ref) const {
    return ref.isEmpty() ? QString("—") : ModelLabels::nameFor(m_models,ref);
}

QString TrainingPanel::datasetName(const QString &id) const {
    for (const auto &value : m_datasets) if (value.toObject()["id"].toString()==id) return value.toObject()["name"].toString(id);
    return id.isEmpty() ? QString("—") : id;
}

void TrainingPanel::refreshDatasets(const QString &selectId) {
    if (!m_client || !m_client->isReady()) return;
    m_client->get("/datasets", [this, selectId](int status, const QJsonDocument &doc) {
        if (status != 200 || !doc.isArray()) { setStatus("Could not refresh datasets. Your current selection is preserved.","warn",false); return; }
        const auto prev=m_datasetCombo->currentText();
        auto *draft=m_configuring?qobject_cast<QComboBox *>(m_dialogEditors.value("dataset")):nullptr;
        const auto draftText=draft?draft->currentText():QString();
        m_datasets = doc.array(); m_datasetsKnown=true;
        m_datasetCombo->blockSignals(true);
        m_datasetCombo->clear();
        for (const auto &v : doc.array()) {
            const QJsonObject m = v.toObject();
            m_datasetCombo->addItem(m.value("name").toString(), m.value("id").toString());
        }
        m_datasetCombo->blockSignals(false);
        if (!selectId.isEmpty()) {
            const int ix = m_datasetCombo->findData(selectId);
            if (ix >= 0) m_datasetCombo->setCurrentIndex(ix);
        } else if (prev.isEmpty() && !m_wantedDataset.isEmpty()) {
            // A saved dataset waits for the list; it is selected once it is known to be imported.
            if (selectValue(m_datasetCombo, m_wantedDataset, false) && !m_configuring) m_wantedDataset.clear();
        } else {
            applyPreservedText(m_datasetCombo, prev, false);
        }
        if (draft) { selectValue(draft, selectId.isEmpty()?draftText:m_datasetCombo->currentText(), false); if (m_staleDatasetCheckPending) clearStaleDraftDataset(); }
        // A run shown before the dataset list arrived names its dataset now.
        refreshRunList(); updateComparison();
        if (!m_displayedJob.value("id").toString().isEmpty()) renderJob(m_displayedJob);
    });
}

void TrainingPanel::onQuantizationToggled() {
    if (m_qloraCheck->isChecked()) {
        m_quantCombo->setCurrentIndex(m_quantCombo->findText("4-bit (NF4)"));
        m_quantCombo->setEnabled(m_quantizationAvailable);
    } else {
        m_quantCombo->setCurrentIndex(m_quantCombo->findText("None"));
        m_quantCombo->setEnabled(m_quantizationAvailable);
    }
}

void TrainingPanel::onBrowseBaseModel() {
    const QString path = QFileDialog::getExistingDirectory(
        m_configuring?static_cast<QWidget *>(m_runDialog):this, "Select base model directory");
    if (!path.isEmpty()) {
        selectValue(m_configuring?qobject_cast<QComboBox *>(m_dialogEditors["baseModel"]):m_modelCombo, path, true);
    }
}

void TrainingPanel::onBrowseDataset() { openDatasetImport(0); }

void TrainingPanel::setDatasetDownloads(DatasetDownloads *downloads) {
    if (m_datasetDownloads==downloads) return;
    if (m_datasetDownloads) {
        disconnect(m_datasetDownloads,nullptr,this,nullptr);
        if (m_datasetDownloads->parent()==this) m_datasetDownloads->deleteLater();
    }
    m_datasetDownloads=downloads;
    if (!downloads) return;
    if (m_client) downloads->setBackendClient(m_client);
    connect(downloads,&DatasetDownloads::finished,this,[this](const QJsonObject &dataset) {
        setStatus(QString("Downloaded dataset \"%1\" (%2).").arg(dataset["name"].toString(),countOf(dataset["rows"].toInt(),"row")),"ok");
        // Selected only when nothing else is: a download from the Model Hub must not change a chosen dataset.
        refreshDatasets(m_datasetCombo->currentText().isEmpty()?dataset["id"].toString():QString());
    });
    connect(downloads,&DatasetDownloads::failed,this,[this](const QString &repo,const QString &message) {
        setStatus(QString("Dataset download from %1 failed: %2").arg(repo,message),"error",false);
    });
}

void TrainingPanel::openDatasetImport(int source,const QString &argument) {
    QWidget *parent=m_configuring?static_cast<QWidget *>(m_runDialog):window();
    auto *dialog=new DatasetImportDialog(m_client,m_datasetDownloads,parent);
    connect(dialog,&DatasetImportDialog::imported,this,[this](const QString &id,const QString &name) {
        setStatus(QString("Imported dataset \"%1\".").arg(name),"ok");
        refreshDatasets(id);
    });
    if (source==1) dialog->openHub(argument);
    else if (source==2) dialog->openPaste();
    else dialog->openFile(argument);
}

QString TrainingPanel::quantizationCode() const {
    const QString t = m_quantCombo->currentText();
    if (t.startsWith("4-bit")) return "4bit";
    if (t.startsWith("8-bit")) return "8bit";
    return "none";
}

void TrainingPanel::onStart() {
    if (!m_startButton->isEnabled()) return;
    if (!m_client || !m_client->isReady()) {
        setStatus("Backend not connected.", "error");
        return;
    }
    const QString baseText = m_modelCombo->currentText().trimmed();
    if (baseText.isEmpty()) {
        setStatus("Select or type a base model.", "error");
        return;
    }
    if (const auto reason=untrainableReason(m_modelCombo,baseText); !reason.isEmpty()) {
        setStatus(reason, "error");
        return;
    }
    const QString dsText = m_datasetCombo->currentText().trimmed();
    const int di = m_datasetCombo->findText(dsText);
    if (di < 0) {
        setStatus("Select an ingested dataset.", "error");
        return;
    }

    const int mi = m_modelCombo->findText(baseText);
    QJsonObject body;
    body["base_model"] = mi >= 0 ? m_modelCombo->itemData(mi).toString() : baseText;
    body["dataset_id"] = m_datasetCombo->itemData(di).toString();
    body["name"] = m_adapterNameEdit->text().trimmed();
    body["rank"] = m_rankSpin->value();
    body["alpha"] = m_alphaSpin->value();
    body["dropout"] = m_dropoutSpin->value();
    body["validation_split"] = m_validationSpin->value()/100.0;
    body["target_modules"] = m_targetModules->currentText();
    body["quantization"] = quantizationCode();
    body["epochs"] = m_epochsSpin->value();
    body["max_steps"] = 0;
    body["learning_rate"] = m_lrSpin->value();
    body["batch_size"] = m_batchSpin->value();
    body["warmup_ratio"] = m_warmupSpin->value();
    body["max_length"] = m_maxLengthSpin->value();

    const auto previousJob=m_displayedJob;
    m_selectedRunId.clear(); m_cancelPending=false;
    showComparison(false);
    m_runScroll->verticalScrollBar()->setValue(0);
    ++m_jobsRequest; // Ignore list replies issued before this submission.
    m_startButton->setEnabled(false);
    m_loadPreset->setEnabled(false);
    clearRunView(); updatePageState();
    m_runName->setText(m_adapterNameEdit->text().trimmed().isEmpty() ? "New training run" : m_adapterNameEdit->text().trimmed());
    m_badge->setText("Preparing…");
    m_runMeta->setText("Waiting for the backend to accept this run.");
    m_epochLabel->setText("Waiting for the first step");
    m_progressLabel->setText("Preparing your run…");
    m_startButton->setText("Preparing…");
    setStatus("Submitting training job...");
    m_client->post("/training/start", body,
        [this,previousJob](int status, const QJsonDocument &doc) {
            if (status != 202) {
                m_runs->setEnabled(true);
                m_loadPreset->setEnabled(true);
                m_startButton->setEnabled(true);
                if (!previousJob.isEmpty()) { m_selectedRunId=previousJob["id"].toString(); renderJob(previousJob); refreshRunList(); }
                else clearRunView();
                updatePageState();
                m_progressLabel->setText("Ready to retry");
                m_startButton->setText("Start Training");
                const QString msg = doc.object().value("detail").isString()
                    ? doc.object()["detail"].toString()
                    : QString("HTTP %1").arg(status);
                setStatus("Could not start training: " + msg, "error");
                return;
            }
            m_startButton->setText("Training…");
            m_jobId = doc.object()["id"].toString();
            m_selectedRunId=m_jobId; closeRunDialog(); setStatus({});
            QStringList warnings;
            for (const QJsonValue &w : doc.object()["warnings"].toArray()) warnings << w.toString();
            if (!warnings.isEmpty()) setStatus(warnings.join(' '), "warn");   // shown, never a refusal
            refreshJobs();
            m_lastMessage.clear();
            m_progress->setValue(0);
            m_progressLabel->setText("Queued");
            addRunEvent("Training request accepted. Waiting for measured steps.","info",m_jobId,"queued");
            for (const QString &w : warnings) addRunEvent(w,"warn",m_jobId,"start-warning");
            updateRunActions();
            m_pollTimer->start();
            onPollStatus();
        });
}

bool TrainingPanel::canStopActiveRun() const {
    if (m_jobId.isEmpty() || m_cancelPending || !m_client || !m_client->isReady()) return false;
    for (const auto &value : m_jobs) {
        const auto job=value.toObject();
        if (job["id"].toString()==m_jobId) return job["status"]=="running" || job["status"]=="queued";
    }
    return true;   // just started: the run list has not caught up yet
}

void TrainingPanel::onStop() {
    if (!canStopActiveRun()) return;
    const bool onScreen=m_displayedJob.value("id").toString()==m_jobId;
    m_cancelPending=true; updateRunActions();
    if (onScreen) m_badge->setText("Stopping…");
    addRunEvent("Stop requested. Waiting for the current step to finish.","warn",m_jobId);
    const auto id=m_jobId;
    m_client->post("/training/cancel/" + id, QJsonObject(),
        [this,id](int status, const QJsonDocument &) {
            if (m_jobId != id) return;
            if (status == 200) {
                setStatus("Cancelling...");
            } else {
                m_cancelPending=false; renderJob(m_displayedJob);
                addRunEvent(QString("Stop request failed (HTTP %1).").arg(status),"error",id);
                setStatus(QString("Cancel request failed (HTTP %1).").arg(status), "error");
            }
        });
}

void TrainingPanel::onPollStatus() {
    if (m_jobId.isEmpty() || m_pollPending) return;
    if (!m_client || !m_client->isReady()) {
        reportPollingStatus("Training status unavailable. Reconnecting; the backend may still be training.","warn");
        return;
    }
    const QString id=m_jobId;
    m_pollPending=true;
    m_client->get("/training/status/" + id,
        [this,id](int status, const QJsonDocument &doc) {
            m_pollPending=false;
            if (m_jobId != id) return;
            if (status != 200 || !doc.isObject()) {
                if (status == 404) {
                    m_pollTimer->stop();
                    finishJob("The backend no longer has this training job. Showing its last recorded measurements.","error");
                    m_badge->setText("Unavailable"); applyStatusTone(m_badge,"error");
                } else reportPollingStatus(QString("Status request failed (HTTP %1). Retrying; the job may still be running.").arg(status),"warn");
                return;
            }
            const auto job=doc.object();
            displayJob(job);
            emit activeJobProgress(job);
            const QString st=job["status"].toString();
            const QString message=job["message"].toString();
            if (!message.isEmpty() && message!=m_lastMessage) {
                m_lastMessage=message; addRunEvent(message,st=="error"?"error":st=="done"?"success":st=="cancelled"?"warn":"info",id,"message:"+QString::number(job["current_step"].toInt())+":"+st+":"+message);
            }
            if (st=="done" || st=="error" || st=="cancelled") {
                m_pollTimer->stop();
                if(st!="cancelled")emit runFinished(st=="done");
                finishJob(message,st=="done" ? "ok" : st=="cancelled" ? "warn" : "error");
            } else reportPollingStatus({});
        });
}

void TrainingPanel::displayJob(const QJsonObject &job) {
    bool found=false;
    for (int i=0;i<m_jobs.size();++i) if (m_jobs[i].toObject()["id"]==job["id"]) { m_jobs[i]=job; found=true; break; }
    if (!found) m_jobs.prepend(job);
    if (m_selectedRunId.isEmpty() || m_selectedRunId==job["id"].toString()) {
        m_selectedRunId=job["id"].toString(); renderJob(job);
    }
    refreshRunList(); updateComparison();
}

void TrainingPanel::renderJob(const QJsonObject &job) {
    const bool sameJob=!m_displayedJob.isEmpty() && m_displayedJob.value("id")==job["id"];
    m_displayedJob=job; recordJobEvents(job);
    const auto precision=job["config"].toObject()["quantization"].toString("none");
    const auto config=job["config"].toObject();
    {
        QStringList line{modelName(job["base_model"].toString()),datasetName(job["dataset_id"].toString()),
                         QString("%1 r%2").arg(precision=="none"?"LoRA":"QLoRA").arg(config["rank"].isDouble()?QString::number(config["rank"].toInt()):"—")};
        const auto started=job["started_at"].toString().isEmpty()?job["created_at"].toString():job["started_at"].toString();
        if (!started.isEmpty()) line << "started "+displayDate(started,true);
        m_runMeta->setText(line.join(" · "));
        m_runMeta->setToolTip(job["base_model"].toString()+"\n"+job["dataset_id"].toString());
    }
    const auto status=job["status"].toString();
    m_timeLabel->setText(status=="done" || status=="cancelled" || status=="error" ? "Duration" : "Time remaining");
    m_badge->setText(status=="running" ? "● Training" : status=="queued" ? "● Queued" : status=="done" ? "✓ Completed" : status=="cancelled" ? "Stopped" : "Failed");
    applyStatusTone(m_badge,status=="running" || status=="done" ? "ok" : status=="error" ? "error" : "warn");
    const bool stopping=m_cancelPending && job["id"].toString()==m_jobId && (status=="running" || status=="queued");
    if (stopping) m_badge->setText("Stopping…");
    updateRunActions();
    auto saved=[](const QJsonValue &value) {
        return value.isNull() || value.isUndefined() ? QString("—") : value.toVariant().toString();
    };
    m_configValues["model"]->setText(modelName(job["base_model"].toString())); m_configValues["model"]->setToolTip(job["base_model"].toString());
    m_configValues["dataset"]->setText(datasetName(job["dataset_id"].toString())); m_configValues["dataset"]->setToolTip(job["dataset_id"].toString());
    m_configValues["method"]->setText(precision=="none" ? "LoRA" : "QLoRA");
    m_configValues["rank"]->setText(saved(config["rank"])+" / "+saved(config["alpha"]));
    m_configValues["lr"]->setText(saved(config["learning_rate"])); m_configValues["epochs"]->setText(saved(config["epochs"])+" · "+saved(config["batch_size"]));
    m_configValues["sequence"]->setText(saved(config["max_length"]));
    m_configValues["validation"]->setText(config["validation_split"].isDouble()?QString::number(config["validation_split"].toDouble()*100,'g',4)+"%":"—");

    const auto raw=QString::fromUtf8(QJsonDocument(job).toJson(QJsonDocument::Indented));
    if (m_rawData->toPlainText()!=raw) {
        const auto previousCursor=m_rawData->textCursor();
        const int anchor=previousCursor.anchor(),position=previousCursor.position();
        const int vertical=m_rawData->verticalScrollBar()->value(),horizontal=m_rawData->horizontalScrollBar()->value();
        m_rawData->setPlainText(raw);
        if (sameJob) {
            auto cursor=m_rawData->textCursor(); const int end=qMax(0,m_rawData->document()->characterCount()-1);
            cursor.setPosition(qMin(anchor,end)); cursor.setPosition(qMin(position,end),QTextCursor::KeepAnchor);
            m_rawData->setTextCursor(cursor); m_rawData->verticalScrollBar()->setValue(vertical); m_rawData->horizontalScrollBar()->setValue(horizontal);
        }
    }
    const auto history=job["history"].toArray();
    const int total=job["total_steps"].toInt();
    const int step=job["current_step"].toInt();
    m_lossChart->setHistory(history,total);
    m_lrChart->setHistory(history,total);
    m_gradChart->setHistory(history,total);
    m_runName->setText(job["name"].toString("Training run"));
    m_progress->setValue(TrainingFormat::progressPercent(step,total,job["progress"].toDouble(),status));
    m_progressLabel->setText(QString("%1% · %2").arg(m_progress->value()).arg(status));
    m_stepLabel->setText(QString("Step %1 / %2").arg(step).arg(total>0?QString::number(total):"—"));
    auto number=[](QJsonValue value) {
        return value.isDouble() && std::isfinite(value.toDouble()) ? QString::number(value.toDouble(),'g',5) : QString("—");
    };
    QJsonValue validation, rate, gradient, epoch;
    double elapsed=0;
    for (const auto &v : history) {
        const auto row=v.toObject();
        if (row.contains("eval_loss")) validation=row["eval_loss"];
        if (row.contains("learning_rate")) rate=row["learning_rate"];
        if (row.contains("grad_norm")) gradient=row["grad_norm"];
        if (row.contains("epoch")) epoch=row["epoch"];
        elapsed=row["elapsed_seconds"].toDouble(elapsed);
    }
    const auto lastLoss=TrainingFormat::latestLoss(history);
    const QJsonValue latestLoss=lastLoss ? QJsonValue(*lastLoss) : QJsonValue();
    m_lossTitle->setText(TrainingFormat::lossLabel(status));
    m_lossReading->setText(lastLoss ? QString::number(*lastLoss,'f',3) : QString("—"));
    m_validationReading->setText(number(validation));
    m_throughputReading->setText("—"); m_remainingReading->setText("—");
    QString timing="Time remaining: —";
    // Use differences between measured steps, so model loading and evaluation
    // before the first sample are not treated as optimiser throughput.
    QJsonObject first, last;
    for (const auto &v : history) {
        const auto row=v.toObject();
        if (!row["loss"].isDouble() || !row["elapsed_seconds"].isDouble()) continue;
        if (first.isEmpty()) first=row;
        last=row;
    }
    const double steps=last["step"].toDouble()-first["step"].toDouble();
    const double seconds=last["elapsed_seconds"].toDouble()-first["elapsed_seconds"].toDouble();
    if (steps>0 && seconds>0 && job["status"].toString()=="running" && total>step) {
        const double remaining=seconds/steps*(total-step);
        if (std::isfinite(remaining)) {
            m_remainingReading->setText(TrainingTime::duration(remaining));
            timing=QString("~%1 left · %2 steps/s")
                .arg(TrainingTime::duration(remaining)).arg(steps/seconds,0,'f',2);
        }
    }
    const bool finished=status=="done" || status=="cancelled" || status=="error";
    if (steps>0 && seconds>0) m_throughputReading->setText(QString::number(steps/seconds,'f',2));
    m_statNotes[2]->setText(steps>0 && seconds>0 ? (finished?"steps / second · run average":"steps / second")
                                                 : finished?"Not measured in this run":"steps / second · after two samples");
    QJsonArray throughput; QJsonObject previous;
    for (const auto &value : history) {
        const auto row=value.toObject();
        if (!row["loss"].isDouble() || !row["elapsed_seconds"].isDouble()) continue;
        const double ds=row["step"].toDouble()-previous["step"].toDouble();
        const double dt=row["elapsed_seconds"].toDouble()-previous["elapsed_seconds"].toDouble();
        if (!previous.isEmpty() && ds>0 && dt>0) throughput.append(QJsonObject{{"step",row["step"]},{"step_rate",ds/dt}});
        previous=row;
    }
    m_throughputChart->setHistory(throughput,total);
    m_epochLabel->setText(QString("%1  ·  %2%")
        .arg(TrainingFormat::epochText(epoch.isDouble()?epoch.toDouble():std::nan(""),config["epochs"].toInt()))
        .arg(m_progress->value()));
    if (!first.isEmpty() && first["loss"].toDouble()>0 && latestLoss.isDouble()) {
        const double change=latestLoss.toDouble()/first["loss"].toDouble()-1;
        m_statNotes[0]->setText(QString("%1 %2% from first sample").arg(change<=0?"↓":"↑").arg(std::abs(change*100),0,'f',1));
        setLossTrend(change<0?"good":change>0?"bad":QString());   // lower loss is better
    } else { m_statNotes[0]->setText("Waiting for first sample"); setLossTrend({}); }
    const auto adapter=job["adapter_id"].toString();
    m_tryAdapter->setProperty("adapterId",adapter); m_tryAdapter->setProperty("runName",job["name"].toString(adapter));
    m_tryAdapter->setVisible(status=="done" && !adapter.isEmpty());
    const auto began=QDateTime::fromString(job["started_at"].toString(),Qt::ISODate);
    const auto ended=QDateTime::fromString(job["finished_at"].toString(),Qt::ISODate);
    if (began.isValid() && (ended.isValid() || status=="running" || status=="queued")) elapsed=qMax(qint64(0),began.secsTo(ended.isValid()?ended:QDateTime::currentDateTimeUtc()));
    m_statNotes[1]->setText(validation.isDouble()?"Held-out samples":config["validation_split"].toDouble()>0?"Awaiting validation":"Validation not enabled");
    m_statNotes[3]->setText(TrainingTime::duration(elapsed)+" elapsed");
    if (status=="done" || status=="cancelled" || status=="error")
        m_remainingReading->setText(TrainingTime::duration(elapsed));
    markEmptyReadings({m_lossReading,m_validationReading,m_throughputReading,m_remainingReading});
}

void TrainingPanel::refreshJobs() {
    if (!m_client || !m_client->isReady()) return;
    const int request=++m_jobsRequest;
    m_client->get("/training/jobs",[this,request](int status,const QJsonDocument &doc) {
        if (request!=m_jobsRequest) return;
        if (status!=200 || !doc.isArray()) { setStatus("Could not refresh training runs. Existing measurements are preserved.","warn",false); return; }
        m_jobs=doc.array(); m_jobsKnown=true;
        bool selectedExists=false;
        for (const auto &value : m_jobs) selectedExists |= value.toObject()["id"].toString()==m_selectedRunId;
        if (!selectedExists && m_selectedRunId!=m_jobId) m_selectedRunId.clear();
        if (m_jobs.isEmpty() && m_jobId.isEmpty() && m_startButton->isEnabled()) { m_selectedRunId.clear(); clearRunView(); }
        QString active;
        for (const auto &value : m_jobs) {
            const auto job=value.toObject();
            if (active.isEmpty() && isLive(job)) active=job["id"].toString();
        }
        // A run asked for from elsewhere (Home, Library, search, Recents) wins once the list has it.
        if (!m_pendingRun.isEmpty()) {
            const auto wanted=m_pendingRun; m_pendingRun.clear();
            bool listed=false;
            for (const auto &value : m_jobs) listed |= value.toObject()["id"].toString()==wanted;
            if (listed) m_selectedRunId=wanted;
            else setStatus("That run is no longer in the local training history.","warn");
        }
        if (!m_selectedRunId.isEmpty())
            for (const auto &value : m_jobs) if (value.toObject()["id"].toString()==m_selectedRunId && m_displayedJob.value("id")!=value.toObject()["id"]) renderJob(value.toObject());
        if (m_selectedRunId.isEmpty() && !m_jobs.isEmpty()) {
            m_selectedRunId=active.isEmpty()?m_jobs.first().toObject()["id"].toString():active;
            for (const auto &value : m_jobs) if (value.toObject()["id"].toString()==m_selectedRunId) renderJob(value.toObject());
        }
        refreshRunList(); refreshComparisonOptions(); updatePageState();
        // Reattach to a job still running after switching/reopening the page.
        if (m_jobId.isEmpty() && m_startButton->isEnabled() && !active.isEmpty()) {
            m_jobId=active; m_lastMessage.clear();
            m_startButton->setEnabled(false); m_startButton->setText("Training…");
            m_loadPreset->setEnabled(false);
            updateRunActions();
            m_pollTimer->start(); onPollStatus();
        }
    });
}

void TrainingPanel::followDisplayedRunInComparison() {
    const int index=m_compareA->findData(m_displayedJob.value("id").toString());
    if (index>0) m_compareA->setCurrentIndex(index);   // restores that run's baseline
}

void TrainingPanel::refreshComparisonOptions() {
    for (auto *combo : {m_compareA,m_compareB}) {
        const auto selected=combo->currentData().toString();
        const QSignalBlocker blocker(combo);
        combo->clear();
        combo->addItem(combo==m_compareA ? "Choose a run" : "Choose a baseline",QString());
        for (const auto &value : m_jobs) {
            const auto job=value.toObject();
            combo->addItem(TrainingFormat::runLabel(job),job["id"].toString());
        }
        const int index=combo->findData(selected);
        combo->setCurrentIndex(qMax(0,index));
    }
    updateComparison();
}

void TrainingPanel::updateComparison() {
    const int previousScroll=m_comparisonTable->verticalScrollBar()->value();
    const auto first=m_compareA->currentData().toString(), second=m_compareB->currentData().toString();
    QJsonObject a,b;
    for (const auto &value : m_jobs) {
        const auto job=value.toObject();
        if (job["id"].toString()==first) a=job;
        if (job["id"].toString()==second) b=job;
    }
    const bool ready=!a.isEmpty() && !b.isEmpty() && first!=second;
    m_comparisonTable->setRowCount(0);
    const auto ah=ready ? a["history"].toArray() : QJsonArray();
    const auto bh=ready ? b["history"].toArray() : QJsonArray();
    const int total=ready ? qMax(a["total_steps"].toInt(),b["total_steps"].toInt()) : 0;
    m_compareLoss->setComparison(ah,bh,total);
    m_compareRate->setComparison(ah,bh,total);
    m_compareGradient->setComparison(ah,bh,total);
    if (!ready) {
        m_comparisonHint->setText(!first.isEmpty() && first==second ? "Choose two different runs to compare." :
            "Choose two runs above. Their measured curves and settings will appear here.");
        m_compareSummary->setText(m_comparisonHint->text());
        return;
    }
    QString hint="A: orange · B: blue · Solid: training · Dashed: validation. Shared axes use actual optimiser steps.";
    if (a["base_model"]!=b["base_model"] || a["dataset_id"]!=b["dataset_id"])
        hint+=" Different models or datasets: loss values may not be directly comparable.";
    if (ah.isEmpty() || bh.isEmpty()) hint+=" One or both runs have no recorded measurements.";
    hint+=" Charts show the retained history (up to 1,000 entries per run).";
    m_comparisonHint->setText(hint);
    auto text=[](const QJsonValue &value) {
        if (value.isDouble()) return std::isfinite(value.toDouble()) ? QString::number(value.toDouble(),'g',6) : QString("—");
        return value.isNull() || value.isUndefined() ? QString("—") : value.toVariant().toString();
    };
    auto row=[this,&text](const QString &label,const QJsonValue &av,const QJsonValue &bv) {
        const int i=m_comparisonTable->rowCount(); m_comparisonTable->insertRow(i);
        m_comparisonTable->setItem(i,0,new QTableWidgetItem(label));
        m_comparisonTable->setItem(i,1,new QTableWidgetItem(text(av)));
        m_comparisonTable->setItem(i,2,new QTableWidgetItem(text(bv)));
    };
    for (const auto &field : {qMakePair(QString("name"),QString("Run")),qMakePair(QString("status"),QString("Status")),
         qMakePair(QString("base_model"),QString("Base model")),qMakePair(QString("dataset_id"),QString("Dataset")),
         qMakePair(QString("final_loss"),QString("Final loss")),qMakePair(QString("current_step"),QString("Completed steps"))}) {
        if (field.first=="final_loss") {
            // The same loss the run list and headline show: the last logged step.
            const auto al=TrainingFormat::latestLoss(ah), bl=TrainingFormat::latestLoss(bh);
            row(field.second,al?QJsonValue(*al):QJsonValue(),bl?QJsonValue(*bl):QJsonValue());
        } else if (field.first=="base_model") row(field.second,modelName(a[field.first].toString()),modelName(b[field.first].toString()));
        else if (field.first=="dataset_id") row(field.second,datasetName(a[field.first].toString()),datasetName(b[field.first].toString()));
        else row(field.second,a[field.first],b[field.first]);
    }
    auto latest=[](const QJsonArray &history,const QString &key) {
        QJsonValue result;
        for (const auto &value : history) {
            // operator[] can return a reference into the temporary object on
            // older Qt builds. Keep an owned value beyond this statement.
            const QJsonValue v=value.toObject().value(key);
            if (v.isDouble() && std::isfinite(v.toDouble())) result=v;
        }
        return result;
    };
    row("Latest validation loss",latest(ah,"eval_loss"),latest(bh,"eval_loss"));
    const auto ac=a["config"].toObject(),bc=b["config"].toObject();
    const QList<QPair<QString,QString>> fields{{"quantization","Weight precision"},{"rank","Rank"},{"alpha","Alpha"},
        {"dropout","Dropout"},{"epochs","Epochs"},{"learning_rate","Learning rate"},{"batch_size","Batch size"},
        {"max_length","Max sequence length"},{"target_modules","Target modules"},{"warmup_ratio","Warmup ratio"},
        {"validation_split","Validation holdout"},{"seed","Seed"}};
    auto percent=[](const QJsonValue &value) { return value.isDouble() ? QJsonValue(QString::number(value.toDouble()*100,'g',4)+"%") : value; };
    for (const auto &field : fields) {
        if (field.first=="validation_split") row(field.second,percent(ac[field.first]),percent(bc[field.first]));
        else row(field.second,ac[field.first],bc[field.first]);
    }
    m_comparisonTable->resizeRowsToContents();
    m_comparisonTable->verticalScrollBar()->setValue(previousScroll);
    m_compareSummary->setText("Run A  "+TrainingFormat::runLabel(a)+"   ·   Baseline  "+TrainingFormat::runLabel(b)+"   ·   Orange: run A, blue: baseline");
}

void TrainingPanel::finishJob(const QString &message, const QString &tone) {
    m_cancelPending=false;
    m_runs->setEnabled(true);
    m_loadPreset->setEnabled(true);
    if (m_selectedRunId==m_jobId)
        m_progressLabel->setText(tone == "ok" ? "Training complete" : tone == "warn" ? "Training stopped" : "Training interrupted");
    m_startButton->setText("Start Training");
    const QString ended=m_jobId;
    m_jobId.clear();
    if (!ended.isEmpty()) emit activeJobEnded(ended);
    m_startButton->setEnabled(true);
    updateRunActions();
    setStatus(message, tone);
    refreshJobs();
    if (tone == "ok")
        emit trainingCompleted();
}

void TrainingPanel::setStatus(const QString &text, const QString &tone, bool dialogFeedback) {
    m_statusLabel->setText(text); m_statusLabel->setVisible(!text.isEmpty());
    if (m_feedbackFrame) { m_feedbackFrame->setVisible(!text.isEmpty()); m_feedbackHolder->setVisible(!text.isEmpty()); }
    if (m_dialogStatus && dialogFeedback) {
        m_dialogStatus->setText(text); applyStatusTone(m_dialogStatus,tone);
        for (auto *button : m_runDialog->findChildren<QPushButton *>())
            if (button->property("dialogStart").toBool()) button->setEnabled(m_startButton->isEnabled());
    }
    applyStatusTone(m_statusLabel, tone);
    if (m_dialogStatus) for (auto *button : m_runDialog->findChildren<QPushButton *>())
        if (button->property("dialogStart").toBool()) button->setEnabled(m_startButton->isEnabled());
}

QString TrainingPanel::settingsJson() const {
    QJsonObject obj;
    obj["baseModel"] = m_modelCombo->currentText();
    obj["dataset"] = m_datasetCombo->currentText().isEmpty() ? m_wantedDataset : m_datasetCombo->currentText();
    obj["adapterName"] = m_adapterNameEdit->text();
    obj["targetModules"] = m_targetModules->currentText();
    obj["rank"] = m_rankSpin->value();
    obj["alpha"] = m_alphaSpin->value();
    obj["dropout"] = m_dropoutSpin->value();
    obj["validationSplit"] = m_validationSpin->value();
    obj["quantization"] = m_quantCombo->currentText();
    obj["epochs"] = m_epochsSpin->value();
    obj["learningRate"] = m_lrSpin->value();
    obj["batchSize"] = m_batchSpin->value();
    obj["warmup"] = m_warmupSpin->value();
    obj["maxLength"] = m_maxLengthSpin->value();
    obj["qlora"] = m_qloraCheck->isChecked();
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

void TrainingPanel::applySettingsJson(const QString &json) {
    QJsonParseError err;
    auto doc = QJsonDocument::fromJson(json.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return;
    auto o = doc.object();
    if (o.contains("baseModel")) selectValue(m_modelCombo, o["baseModel"].toString(), true);
    if (o.contains("dataset")) {
        // An unknown dataset is remembered, not shown: the run dialog says when it is gone.
        const auto dataset=o["dataset"].toString();
        m_wantedDataset=selectValue(m_datasetCombo, dataset, false) ? QString() : dataset.trimmed();
    }
    if (o.contains("adapterName")) m_adapterNameEdit->setText(o["adapterName"].toString());
    if (o.contains("targetModules")) m_targetModules->setCurrentText(o["targetModules"].toString());
    if (o.contains("rank")) m_rankSpin->setValue(o["rank"].toInt());
    if (o.contains("alpha")) m_alphaSpin->setValue(o["alpha"].toInt());
    if (o.contains("dropout")) m_dropoutSpin->setValue(o["dropout"].toDouble());
    if (o.contains("validationSplit")) m_validationSpin->setValue(o["validationSplit"].toDouble());
    if (o.contains("epochs")) m_epochsSpin->setValue(o["epochs"].toInt());
    if (o.contains("learningRate")) m_lrSpin->setValue(o["learningRate"].toDouble());
    if (o.contains("batchSize")) m_batchSpin->setValue(o["batchSize"].toInt());
    if (o.contains("warmup")) m_warmupSpin->setValue(o["warmup"].toDouble());
    if (o.contains("maxLength")) m_maxLengthSpin->setValue(o["maxLength"].toInt());
    if (o.contains("qlora")) m_qloraCheck->setChecked(o["qlora"].toBool());
    if (o.contains("quantization")) m_quantCombo->setCurrentText(o["quantization"].toString());
    if (!m_quantizationAvailable) applyQuantizationAvailability();
}

void TrainingPanel::resizeEvent(QResizeEvent *event) {
    BasePanel::resizeEvent(event);
    updateResponsiveLayout();
}

void TrainingPanel::reuseRun() {
    if (m_displayedJob.isEmpty()) return;
    const auto c=m_displayedJob.value("config").toObject();
    auto preset=QJsonDocument::fromJson(settingsJson().toUtf8()).object();
    // Only replace settings actually recorded in this run; older jobs may lack fields.
    const QList<QPair<QString,QString>> fields{{"rank","rank"},{"alpha","alpha"},{"dropout","dropout"},
        {"epochs","epochs"},{"batch_size","batchSize"},{"learning_rate","learningRate"},
        {"max_length","maxLength"},{"target_modules","targetModules"},{"warmup_ratio","warmup"}};
    for (const auto &field : fields) if (c.contains(field.first)) preset[field.second]=c[field.first];
    if (c["validation_split"].isDouble()) preset["validationSplit"]=c["validation_split"].toDouble()*100;
    preset["baseModel"]=m_displayedJob.value("base_model");
    const auto dataset=m_displayedJob.value("dataset_id").toString();
    const int index=m_datasetCombo->findData(dataset);
    preset["dataset"]=index>=0 ? m_datasetCombo->itemText(index) : dataset;
    preset["adapterName"]=m_displayedJob.value("name").toString()+"-next";
    if (c.contains("quantization")) {
        const auto precision=c["quantization"].toString();
        preset["qlora"]=precision!="none";
        preset["quantization"]=precision=="4bit" ? "4-bit (NF4)" : precision=="8bit" ? "8-bit (bitsandbytes)" : "None";
    }
    openRunDialog(); populateDialogRecipe(preset);
    setStatus("Review this draft, then save the recipe or start training.");
}

void TrainingPanel::refreshTelemetry() {
    if (m_telemetryPending || !m_client || !m_client->isReady()) return;
    m_telemetryPending=true;
    m_client->get("/training/telemetry",[this](int status,const QJsonDocument &doc) {
        m_telemetryPending=false;
        applyTelemetry(status==200 && doc.isObject()?doc.object():QJsonObject());
    });
}

QString TrainingPanel::computeText(const QString &key) const { auto *value=m_computeValues.value(key); return value?value->text():QString(); }
int TrainingPanel::litUtilizationSegments() const { return m_utilization->litSegments(); }

void TrainingPanel::applyTelemetry(const QJsonObject &data) {
    auto number=[](QJsonValue value,int places=0) {
        return value.isDouble() && std::isfinite(value.toDouble()) ? QString::number(value.toDouble(),'f',places) : QString("—");
    };
    auto gb=[](QJsonValue bytes) { return bytes.isDouble()?formatBytes(static_cast<qint64>(bytes.toDouble())):QString("—"); };
    m_computeValues["device"]->setText(data["device"].toString("Device telemetry unavailable"));
    m_computeValues["capacity"]->setText(gb(data["total_bytes"])+" "+data["kind"].toString("memory"));
    m_utilization->applyTelemetry(data);
    m_computeValues["utilizationTitle"]->setText(m_utilization->label());
    m_computeValues["utilization"]->setText(m_utilization->reading());
    const double used=data["used_bytes"].toDouble(),total=data["total_bytes"].toDouble();
    const bool deviceMemoryKnown=data["used_bytes"].isDouble()&&total>0;
    // "6.0 GB of 8.0 GB": device-wide use, under the kind the device reports (VRAM, unified memory, RAM).
    const auto kind=data["kind"].toString();
    m_computeValues["memoryTitle"]->setText(kind.isEmpty()?QString("Memory"):kind.left(1).toUpper()+kind.mid(1));
    m_computeValues["memory"]->setText(deviceMemoryKnown?gb(data["used_bytes"])+" of "+gb(data["total_bytes"]):QString("—"));
    m_computeValues["memory"]->setToolTip(deviceMemoryKnown?"Device-wide usage · "+gb(qMax(0.0,total-used))+" free":"Device-wide memory unavailable");
    m_deviceMemory->setValue(total>0?qBound(0,qRound(used/total*100),100):0);
    m_deviceMemory->setVisible(deviceMemoryKnown);
    // Rows the device does not report are left out rather than shown as "—".
    m_computeValues["temperature"]->setText("Temperature   "+(data["temperature_c"].isDouble()?number(data["temperature_c"])+"°C":"—"));
    m_computeValues["power"]->setText("Power   "+(data["power_w"].isDouble()?number(data["power_w"])+" W":"—"));
    m_computeValues["temperature"]->setVisible(data["temperature_c"].isDouble()); m_computeValues["power"]->setVisible(data["power_w"].isDouble());
    m_computeValues["temperature"]->parentWidget()->setVisible(data["temperature_c"].isDouble() || data["power_w"].isDouble());
    m_computeCard->setToolTip(data["detail"].toString("This backend does not expose device telemetry."));
}

void TrainingPanel::openNewRunWith(const QString &datasetId) {
    const int index=m_datasetCombo->findData(datasetId);
    if (index>=0) { m_datasetCombo->setCurrentIndex(index); m_wantedDataset.clear(); }
    openRunDialog();
}

void TrainingPanel::openRunDialog() {
    if (m_configuring) { m_runDialog->raise(); return; }
    m_configuring=true; ++m_dialogEstimateGeneration;
    const auto screen=m_runDialog->screen(); const auto available=screen?screen->availableGeometry().size():QSize(1024,768);
    const bool shortScreen=available.height()<600;
    m_dialogLayout->setContentsMargins(shortScreen?6:12,shortScreen?6:12,shortScreen?6:12,shortScreen?6:12);
    m_dialogEditors.clear(); m_dialogStatus=nullptr; m_dialogEstimate=nullptr;
    while (auto *item=m_dialogLayout->takeAt(0)) { if (item->widget()) delete item->widget(); delete item; }
    auto *container=new QWidget(m_runDialog); auto *shell=new QVBoxLayout(container); shell->setContentsMargins(shortScreen?8:12,shortScreen?8:12,shortScreen?8:12,shortScreen?8:12); shell->setSpacing(shortScreen?10:14);
    auto *scroll=new QScrollArea(container); scroll->setObjectName("trainingDialogScroll"); scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true); scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); scroll->setMinimumHeight(shortScreen?32:180);
    auto *body=new QWidget(scroll); auto *form=new QVBoxLayout(body); form->setContentsMargins(4,2,12,8); form->setSpacing(18);
    auto text=[body](const QString &value,const char *name) {
        auto *label=new QLabel(value,body); label->setObjectName(name); label->setWordWrap(true); label->setTextFormat(Qt::PlainText); return label;
    };
    auto *dialogHeading=new QHBoxLayout(); auto *dialogTitles=new QVBoxLayout(); dialogTitles->setSpacing(6);
    dialogTitles->addWidget(text("RUN CONFIGURATION","trainingEyebrow")); auto *dialogTitle = text("Configure your next run", "trainingDialogTitle");
    dialogTitle->setProperty("windowDragRegion", true);
    dialogTitles->addWidget(dialogTitle);
    dialogHeading->addLayout(dialogTitles,1);
    dialogHeading->addWidget(Ui::dialogCloseButton(m_runDialog, container), 0, Qt::AlignTop);
    shell->addLayout(dialogHeading);
    if (!shortScreen) shell->addWidget(text("Choose your inputs and training settings in one place.","trainingMicro"));
    // A new run starts with a name no earlier run has; typing an existing one is flagged, not blocked.
    QStringList runNames;
    for (const auto &value : m_jobs) runNames << value.toObject()["name"].toString().trimmed();
    auto *name=new QLineEdit(TrainingFormat::uniqueRunName(m_adapterNameEdit->text(),runNames),body); name->setObjectName("trainingDraft_adapterName"); name->setAccessibleName("Adapter name");
    name->setPlaceholderText("Auto-named when empty"); name->setMaxLength(160); m_dialogEditors["adapterName"]=name;
    auto *nameField=new QVBoxLayout(); nameField->setSpacing(7); auto *nameLabel=text("Adapter name","trainingMicro"); nameLabel->setBuddy(name);
    auto *nameNote=text({},"trainingDraftNameNote"); nameNote->hide();
    auto checkName=[name,nameNote,runNames] {
        const auto typed=name->text().trimmed();
        nameNote->setText(QString("A run named “%1” already exists. Both keep their own results, but they will be hard to tell apart.").arg(typed));
        nameNote->setVisible(!typed.isEmpty() && runNames.contains(typed));
    };
    connect(name,&QLineEdit::textChanged,nameNote,checkName); checkName();
    nameField->addWidget(nameLabel); nameField->addWidget(name); nameField->addWidget(nameNote); form->addLayout(nameField);
    auto *inputs=new QHBoxLayout(); inputs->setSpacing(12);
    if (available.width()<640) inputs->setDirection(QBoxLayout::TopToBottom);
    auto combo=[this,body,text](const QString &key,const QString &title,QComboBox *source) {
        auto *editor=new ComboBox(body); editor->setModel(source->model()); editor->setPlaceholderText(source->placeholderText());
        editor->setMinimumContentsLength(5); editor->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        editor->setCurrentIndex(source->currentIndex());
        editor->setObjectName("trainingDraft_"+key); editor->setAccessibleName(title); m_dialogEditors[key]=editor;
        editor->setProperty("fitPopupToRows",true);   // long model names stay whole in the list
        auto *caption=text(title,"trainingMicro"); caption->setBuddy(editor);
        return qMakePair(caption,editor);
    };
    for (const auto &field : {qMakePair(QString("baseModel"),QString("01 / BASE MODEL")),qMakePair(QString("dataset"),QString("02 / DATASET")),qMakePair(QString("method"),QString("03 / METHOD"))}) {
        auto *source=field.first=="baseModel"?m_modelCombo:field.first=="dataset"?m_datasetCombo:findChild<QComboBox *>("trainingMethod");
        const auto widgets=combo(field.first,field.second,source); auto *column=new QVBoxLayout(); column->setSpacing(7);
        column->addWidget(widgets.first); column->addWidget(widgets.second); inputs->addLayout(column,field.first=="method"?1:2);
    }
    form->addLayout(inputs);
    auto *inputActions=new QHBoxLayout(); auto *folder=new Button("Model folder…",body); folder->setObjectName("trainingDraftFolder");
    inputActions->addWidget(folder); inputActions->addStretch(); form->addLayout(inputActions);
    // The dataset decides what the run learns: what is chosen (kind, rows, two samples, warnings) and
    // the ways to add another. Dropping a dataset file onto the popup opens the import for it.
    auto *datasetCard=new QFrame(body); datasetCard->setObjectName("trainingDatasetCard");
    auto *datasetBox=new QVBoxLayout(datasetCard); datasetBox->setContentsMargins(0,0,0,0); datasetBox->setSpacing(7);
    datasetBox->addWidget(text("Training data","trainingMicro"));
    auto *datasetEmpty=text("No dataset chosen. Add one from a file, Hugging Face or pasted text; you can also drop a file here.","trainingDatasetEmpty");
    datasetBox->addWidget(datasetEmpty);
    auto *datasetPreview=text({},"trainingDatasetPreview"); datasetPreview->hide(); datasetBox->addWidget(datasetPreview);
    auto *datasetWarnings=text({},"trainingDatasetWarnings"); datasetWarnings->hide(); datasetBox->addWidget(datasetWarnings);
    auto *datasetSources=new WrapRowLayout(8);   // wraps in a narrow column instead of forcing it wider
    auto *importDataset=new Button("From file…",datasetCard); importDataset->setObjectName("trainingDraftImport");
    importDataset->setToolTip("Import JSONL, JSON, CSV, Parquet or plain text");
    auto *hubDataset=new Button("From Hugging Face…",datasetCard); hubDataset->setObjectName("trainingDraftHub");
    hubDataset->setToolTip("Search and download a dataset from Hugging Face");
    auto *pasteDataset=new Button("Paste text…",datasetCard); pasteDataset->setObjectName("trainingDraftPaste");
    for (auto *button : {importDataset,hubDataset,pasteDataset}) { button->setAutoDefault(false); datasetSources->addWidget(button); }
    datasetBox->addLayout(datasetSources);
    form->addWidget(datasetCard);
    connect(qobject_cast<QComboBox *>(m_dialogEditors.value("dataset")),&QComboBox::currentTextChanged,this,&TrainingPanel::requestDatasetPreview);
    connect(folder,&QPushButton::clicked,this,&TrainingPanel::onBrowseBaseModel); connect(importDataset,&QPushButton::clicked,this,&TrainingPanel::onBrowseDataset);
    connect(hubDataset,&QPushButton::clicked,this,[this] { openDatasetImport(1); });
    connect(pasteDataset,&QPushButton::clicked,this,[this] { openDatasetImport(2); });
    auto *fields=new QGridLayout(); fields->setHorizontalSpacing(16); fields->setVerticalSpacing(7);
    auto integer=[this,body,text](QGridLayout *grid,int row,int col,const QString &key,const QString &title,QSpinBox *source) {
        auto *editor=new SpinBox(body); editor->setRange(source->minimum(),source->maximum()); editor->setValue(source->value());
        editor->setObjectName("trainingDraft_"+key); editor->setAccessibleName(title); m_dialogEditors[key]=editor;
        auto *caption=text(title,"trainingMicro"); caption->setBuddy(editor);
        grid->addWidget(caption,row*3,col); grid->addWidget(editor,row*3+1,col); grid->setRowMinimumHeight(row*3+2,9); grid->setColumnStretch(col,1);
    };
    auto decimal=[this,body,text](QGridLayout *grid,int row,int col,const QString &key,const QString &title,QDoubleSpinBox *source) {
        auto *editor=new DoubleSpinBox(body); editor->setDecimals(source->decimals()); editor->setRange(source->minimum(),source->maximum());
        editor->setSingleStep(source->singleStep()); editor->setSuffix(source->suffix()); editor->setValue(source->value());
        editor->setObjectName("trainingDraft_"+key); editor->setAccessibleName(title); m_dialogEditors[key]=editor;
        auto *caption=text(title,"trainingMicro"); caption->setBuddy(editor);
        grid->addWidget(caption,row*3,col); grid->addWidget(editor,row*3+1,col); grid->setRowMinimumHeight(row*3+2,9); grid->setColumnStretch(col,1);
    };
    integer(fields,0,0,"epochs","Epochs",m_epochsSpin); decimal(fields,0,1,"learningRate","Learning rate",m_lrSpin);
    integer(fields,1,0,"rank","LoRA rank",m_rankSpin); integer(fields,1,1,"batchSize","Batch size",m_batchSpin);
    decimal(fields,2,0,"validationSplit","Validation holdout (%)",m_validationSpin); form->addLayout(fields);
    auto *advancedToggle=new Button("Advanced settings ▾",body); advancedToggle->setObjectName("trainingDraftAdvanced"); advancedToggle->setCheckable(true); advancedToggle->setFlat(true);
    form->addWidget(advancedToggle,0,Qt::AlignLeft);
    auto *advanced=new QWidget(body); auto *advancedGrid=new QGridLayout(advanced); advancedGrid->setContentsMargins(0,0,0,0); advancedGrid->setHorizontalSpacing(16); advancedGrid->setVerticalSpacing(7);
    integer(advancedGrid,0,0,"alpha","LoRA alpha",m_alphaSpin); decimal(advancedGrid,0,1,"dropout","Dropout",m_dropoutSpin);
    integer(advancedGrid,1,0,"maxLength","Max sequence length",m_maxLengthSpin); decimal(advancedGrid,1,1,"warmup","Warmup ratio",m_warmupSpin);
    const auto modules=combo("targetModules","Target modules",m_targetModules),precision=combo("quantization","Weight precision",m_quantCombo);
    advancedGrid->addWidget(modules.first,6,0); advancedGrid->addWidget(modules.second,7,0);
    advancedGrid->addWidget(precision.first,6,1); advancedGrid->addWidget(precision.second,7,1);
    precision.second->setEnabled(m_quantizationAvailable); precision.second->setToolTip(m_quantizationDetail);
    auto *method=qobject_cast<QComboBox *>(m_dialogEditors["method"]);
    connect(method,&QComboBox::currentIndexChanged,this,[this,precision](int value) {
        const QSignalBlocker blocker(precision.second);
        if (value==0) precision.second->setCurrentIndex(0);
        else if (value==1 && precision.second->currentIndex()==0) precision.second->setCurrentIndex(1);
        queueDialogEstimate();
    });
    connect(precision.second,&QComboBox::currentIndexChanged,this,[this,method](int value) {
        const QSignalBlocker blocker(method); method->setCurrentIndex(value==0?0:1); queueDialogEstimate();
    });
    form->addWidget(advanced); advanced->hide(); connect(advancedToggle,&QPushButton::toggled,advanced,&QWidget::setVisible);
    connect(advancedToggle,&QPushButton::toggled,this,[this] { QTimer::singleShot(0,this,&TrainingPanel::fitRunDialog); });
    m_dialogEstimate=text("Calculating resources for this recipe…","trainingDialogEstimate"); form->addWidget(m_dialogEstimate);
    scroll->setWidget(body); shell->addWidget(scroll,1);
    m_dialogStatus=text(m_jobId.isEmpty()?"":"A run is active. You can save this recipe while it finishes.","statusLabel");
    m_dialogStatus->setObjectName("trainingDialogStatus"); shell->addWidget(m_dialogStatus);
    auto *buttons=new QHBoxLayout(); auto *save=new Button("Save recipe",container); save->setObjectName("trainingDraftSave");
    buttons->addWidget(save); buttons->addStretch();
    auto *start=new Button("Start local training",container); start->setObjectName("primaryBtn"); start->setProperty("dialogStart",true);
    start->setToolTip("Start local training · Ctrl+Enter"); start->setEnabled(m_startButton->isEnabled()); buttons->addWidget(start); shell->addLayout(buttons);
    connect(save,&QPushButton::clicked,this,[this] { if (!validateDialog()) return; applyDialogRecipe(); m_runDialog->accept(); setStatus("Train settings saved.","ok"); });
    connect(start,&QPushButton::clicked,this,[this,start] { if (!validateDialog()) return; applyDialogRecipe(); onStart(); start->setEnabled(m_startButton->isEnabled()); });
    auto *shortcut=new QShortcut(QKeySequence(Qt::CTRL|Qt::Key_Return),container); shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(shortcut,&QShortcut::activated,start,&QPushButton::click);
    for (auto *button : container->findChildren<QPushButton *>()) { button->setAutoDefault(false); button->setDefault(false); }
    for (auto *editor : m_dialogEditors) {
        if (auto *box=qobject_cast<QComboBox *>(editor)) connect(box,&QComboBox::currentTextChanged,this,&TrainingPanel::queueDialogEstimate);
        if (auto *spin=qobject_cast<QSpinBox *>(editor)) connect(spin,&QSpinBox::valueChanged,this,&TrainingPanel::queueDialogEstimate);
        if (auto *spin=qobject_cast<QDoubleSpinBox *>(editor)) connect(spin,&QDoubleSpinBox::valueChanged,this,&TrainingPanel::queueDialogEstimate);
    }
    m_dialogLayout->addWidget(container);
    m_runDialog->setMaximumSize(qMax(360,available.width()-40),qMax(360,available.height()-60));
    m_runDialog->resize(qMin(700,available.width()-40),qMin(720,available.height()-60));
    clearStaleDraftDataset(); requestDatasetPreview();
    wireScrolling(container); fitRunDialog(); m_runDialog->show(); m_runDialog->raise(); m_runDialog->activateWindow(); name->setFocus(); queueDialogEstimate();
}

void TrainingPanel::requestDatasetPreview() {
    auto *dataset=m_configuring?qobject_cast<QComboBox *>(m_dialogEditors.value("dataset")):nullptr;
    auto *preview=m_runDialog->findChild<QLabel *>("trainingDatasetPreview");
    auto *warnings=m_runDialog->findChild<QLabel *>("trainingDatasetWarnings");
    auto *empty=m_runDialog->findChild<QLabel *>("trainingDatasetEmpty");
    if (!dataset || !preview) return;
    const int generation=++m_previewGeneration;
    const int index=m_datasetCombo->findText(dataset->currentText().trimmed());
    if (index<0 || dataset->currentText().trimmed().isEmpty() || !m_client || !m_client->isReady()) {
        preview->hide(); if (warnings) warnings->hide(); if (empty) empty->show();
        QTimer::singleShot(0,this,&TrainingPanel::fitRunDialog); return;
    }
    if (empty) empty->hide();
    const QString id=m_datasetCombo->itemData(index).toString();
    m_client->get("/datasets/"+id+"/preview?limit=2",[this,generation,id](int status,const QJsonDocument &doc) {
        auto *preview=m_runDialog->findChild<QLabel *>("trainingDatasetPreview");
        auto *warnings=m_runDialog->findChild<QLabel *>("trainingDatasetWarnings");
        if (!m_configuring || generation!=m_previewGeneration || !preview) return;
        preview->setVisible(status==200 && doc.isObject());
        if (preview->isVisibleTo(m_runDialog)) {
            QString summary=TrainingFormat::datasetPreviewText(doc.object());
            for (const auto &value : m_datasets) {
                const auto record=value.toObject();
                if (record["id"].toString()!=id) continue;
                const double kb=record["size_kb"].toDouble();
                const auto source=record["source"].toString();
                QStringList facts;
                if (kb>0) facts << QLocale().formattedDataSize(qint64(kb*1024),1,QLocale::DataSizeTraditionalFormat);
                if (source.startsWith("hf:")) facts << "from Hugging Face " + source.mid(3).section('/',0,1);
                if (Linked::isLinked(record)) facts << Linked::label(record);
                if (!facts.isEmpty()) summary.replace(summary.indexOf('\n')<0?summary.size():summary.indexOf('\n'),0," · "+facts.join(" · "));
                break;
            }
            preview->setText(summary);
        }
        QStringList notes;
        for (const auto &value : doc.object()["warnings"].toArray()) notes << "⚠ " + value.toString();
        if (warnings) { warnings->setText(notes.join("\n")); warnings->setVisible(preview->isVisibleTo(m_runDialog) && !notes.isEmpty()); }
        QTimer::singleShot(0,this,&TrainingPanel::fitRunDialog);
    });
}

void TrainingPanel::clearStaleDraftDataset() {
    auto *dataset=m_configuring?qobject_cast<QComboBox *>(m_dialogEditors.value("dataset")):nullptr;
    m_staleDatasetCheckPending=dataset && !m_datasetsKnown;
    if (!dataset || !m_datasetsKnown || !m_dialogStatus) return;
    const auto stale=m_wantedDataset;
    m_wantedDataset.clear();
    if (stale.isEmpty() || selectValue(dataset, stale, false)) return;
    m_dialogStatus->setText(QString("“%1” is no longer an imported dataset, so it was cleared. Choose one, or use Import dataset to add it again.").arg(stale));
    applyStatusTone(m_dialogStatus,"warn");
}

void TrainingPanel::fitRunDialog() {
    auto *dialog=static_cast<SettingsDetailDialog *>(m_runDialog);
    auto *scroll=dialog->findChild<QScrollArea *>("trainingDialogScroll");
    if (!scroll || !scroll->widget()) return;
    // Within the app window (and the screen), like the Hub's utility dialogs.
    const auto screen=dialog->screen(); const int room=qMin(window()->height(),screen?screen->availableGeometry().height():768)-60;
    dialog->fitToContent(scroll,dialog->width(),qMax(360,room));
    // Still taller than the dialog: keep a quiet handle on the bar so the content below the fold is announced.
    QTimer::singleShot(0,this,[scroll] {
        auto *bar=scroll->verticalScrollBar();
        const bool overflow=bar->maximum()>0;
        if (bar->property("scrollHint").toBool()==overflow) return;
        bar->setProperty("scrollHint",overflow); bar->style()->unpolish(bar); bar->style()->polish(bar); bar->update();
    });
}

QJsonObject TrainingPanel::dialogRecipe() const {
    auto preset=QJsonDocument::fromJson(settingsJson().toUtf8()).object();
    for (auto it=m_dialogEditors.begin();it!=m_dialogEditors.end();++it) {
        if (it.key()=="method") continue;
        if (auto *edit=qobject_cast<QLineEdit *>(it.value())) preset[it.key()]=edit->text().trimmed();
        else if (auto *combo=qobject_cast<QComboBox *>(it.value())) preset[it.key()]=combo->currentText().trimmed();
        else if (auto *spin=qobject_cast<QSpinBox *>(it.value())) preset[it.key()]=spin->value();
        else if (auto *spin=qobject_cast<QDoubleSpinBox *>(it.value())) preset[it.key()]=spin->value();
    }
    preset["qlora"]=preset["quantization"].toString()!="None";
    return preset;
}

void TrainingPanel::applyDialogRecipe() {
    for (auto *editor : m_dialogEditors) if (auto *spin=qobject_cast<QAbstractSpinBox *>(editor)) spin->interpretText();
    applySettingsJson(QString::fromUtf8(QJsonDocument(dialogRecipe()).toJson()));
}

void TrainingPanel::populateDialogRecipe(const QJsonObject &recipe) {
    for (auto it=m_dialogEditors.begin();it!=m_dialogEditors.end();++it) {
        if (!recipe.contains(it.key())) continue;
        const QSignalBlocker blocker(it.value()); const auto value=recipe[it.key()];
        if (auto *edit=qobject_cast<QLineEdit *>(it.value())) edit->setText(value.toString());
        else if (auto *combo=qobject_cast<QComboBox *>(it.value())) {
            if (it.key()=="baseModel" || it.key()=="dataset") selectValue(combo, value.toString(), it.key()=="baseModel");
            else { combo->setCurrentText(value.toString()); if (combo->lineEdit()) combo->lineEdit()->setCursorPosition(0); }
        }
        else if (auto *spin=qobject_cast<QSpinBox *>(it.value())) spin->setValue(value.toInt());
        else if (auto *spin=qobject_cast<QDoubleSpinBox *>(it.value())) spin->setValue(value.toDouble());
    }
    const auto precision=qobject_cast<QComboBox *>(m_dialogEditors["quantization"])->currentIndex();
    qobject_cast<QComboBox *>(m_dialogEditors["method"])->setCurrentIndex(precision==0?0:1); queueDialogEstimate();
}

bool TrainingPanel::validateDialog() {
    for (auto *editor : m_dialogEditors) if (auto *spin=qobject_cast<QAbstractSpinBox *>(editor)) spin->interpretText();
    auto invalid=[this](const QString &key,const QString &message) {
        auto *editor=m_dialogEditors.value(key); editor->setProperty("invalid",true); editor->style()->unpolish(editor); editor->style()->polish(editor);
        editor->setFocus(); m_dialogStatus->setText(message); applyStatusTone(m_dialogStatus,"error");
        if (auto *scroll=m_runDialog->findChild<QScrollArea *>("trainingDialogScroll")) scroll->ensureWidgetVisible(editor,0,16);
        return false;
    };
    const auto recipe=dialogRecipe();
    if (recipe["baseModel"].toString().isEmpty()) return invalid("baseModel","Choose a base model or enter its model ID.");
    if (const auto reason=untrainableReason(m_modelCombo,recipe["baseModel"].toString()); !reason.isEmpty()) return invalid("baseModel",reason);
    if (m_datasetCombo->findText(recipe["dataset"].toString())<0) return invalid("dataset","Choose an imported dataset, or use Import dataset to add one.");
    if (!m_quantizationAvailable && recipe["quantization"].toString()!="None") return invalid("quantization",m_quantizationDetail);
    return true;
}

void TrainingPanel::queueDialogEstimate() {
    if (!m_configuring || !m_dialogEstimate) return;
    ++m_dialogEstimateGeneration; m_dialogEstimate->setText("Calculating resources for this recipe…");
    if (m_dialogStatus && m_dialogStatus->property("state")=="error") {
        m_dialogStatus->setText(m_jobId.isEmpty()?"":"A run is active. You can save this recipe while it finishes."); applyStatusTone(m_dialogStatus,{});
    }
    for (auto *editor : m_dialogEditors) if (editor->property("invalid").toBool()) {
        editor->setProperty("invalid",false); editor->style()->unpolish(editor); editor->style()->polish(editor);
    }
    m_dialogEstimateTimer->start();
}

void TrainingPanel::requestDialogEstimate() {
    if (!m_configuring || !m_dialogEstimate) return;
    const auto recipe=dialogRecipe(); const auto base=recipe["baseModel"].toString(),dataset=recipe["dataset"].toString();
    const int mi=m_modelCombo->findText(base),di=m_datasetCombo->findText(dataset);
    if (base.isEmpty() || di<0) { m_dialogEstimate->setText("Choose a model and an imported dataset to estimate resources."); return; }
    if (!m_client || !m_client->isReady()) { m_dialogEstimate->setText("Connect to the local backend to estimate resources."); return; }
    const auto precision=recipe["quantization"].toString();
    const QJsonObject body{{"base_model",mi>=0?m_modelCombo->itemData(mi).toString():base},{"dataset_id",m_datasetCombo->itemData(di).toString()},
        {"rank",recipe["rank"]},{"epochs",recipe["epochs"]},{"batch_size",recipe["batchSize"]},{"max_length",recipe["maxLength"]},
        {"target_modules",recipe["targetModules"]},{"quantization",precision.startsWith("4-bit")?"4bit":precision.startsWith("8-bit")?"8bit":"none"},
        {"validation_split",recipe["validationSplit"].toDouble()/100}};
    const int generation=m_dialogEstimateGeneration;
    const auto advice=TrainingFormat::memoryAdvice(recipe["batchSize"].toInt(),recipe["maxLength"].toInt(),recipe["rank"].toInt(),
                                                   m_quantizationAvailable,precision!="None");
    m_client->post("/training/estimate",body,[this,generation,advice](int status,const QJsonDocument &doc) {
        if (!m_configuring || generation!=m_dialogEstimateGeneration || !m_dialogEstimate) return;
        if (status!=200 || !doc.isObject()) { m_dialogEstimate->setText("Resource estimate unavailable. Change a setting to retry. Training can still be started."); return; }
        const auto estimate=doc.object(); const auto memory=estimate["memory"].toObject();
        const double low=estimate["memory_low_bytes"].toDouble(),high=estimate["memory_high_bytes"].toDouble(),available=memory["available_bytes"].toDouble();
        auto gb=[](double bytes) { return formatBytes(static_cast<qint64>(bytes)); };
        QString summary=high>0 ? TrainingFormat::memoryRange(low,high)+" estimated" : "Memory estimate unavailable for this model";
        if (available>0) summary+=" · "+gb(available)+" "+memory["kind"].toString()+" available";
        if (available>0 && high>available) summary+="\n"+advice;
        summary+="\nAdvisory estimate; actual usage depends on the training workload.";
        m_dialogEstimate->setText(summary); m_dialogEstimate->setToolTip(estimate["assumptions"].toString()+"\n"+estimate["detail"].toString());
        QTimer::singleShot(0,this,&TrainingPanel::fitRunDialog);   // the estimate (and any warning) may need more room
    });
}

void TrainingPanel::closeRunDialog() {
    if (!m_configuring) return;
    m_configuring=false; ++m_dialogEstimateGeneration; m_dialogEstimateTimer->stop();
    m_runDialog->hide(); m_dialogStatus=nullptr; m_dialogEstimate=nullptr;
}

void TrainingPanel::setLossTrend(const QString &trend) {
    auto *note=m_statNotes.value(0);
    if (!note || note->property("trend").toString()==trend) return;
    note->setProperty("trend",trend); note->style()->unpolish(note); note->style()->polish(note);
}

void TrainingPanel::reportPollingStatus(const QString &message,const QString &tone) {
    if (!tone.isEmpty()) { setStatus(message,tone,false); m_runHealthWarning=true; m_runHealthMessage=message; }
    else if (m_runHealthWarning) {
        m_runHealthWarning=false;
        if (m_statusLabel->text()==m_runHealthMessage) setStatus({}, {},false);
        m_runHealthMessage.clear();
    }
}

void TrainingPanel::changeEvent(QEvent *event) {
    BasePanel::changeEvent(event);
    if ((event->type()==QEvent::StyleChange || event->type()==QEvent::PaletteChange) && !m_appearanceRefreshPending) {
        m_appearanceRefreshPending=true;
        QTimer::singleShot(0,this,[this] { m_appearanceRefreshPending=false; refreshRunAppearance(); });
    }
}

void TrainingPanel::refreshRunAppearance() {
    if (!m_legend) return;
    if (m_runs) m_runs->doItemsLayout();   // rows are painted; a new interface size changes their height
    if (m_log) for (auto *highlighter : m_log->document()->findChildren<QSyntaxHighlighter *>()) highlighter->rehighlight();
    const bool loss=m_metricTabs->currentIndex()==0;
    m_legend->setText(loss?QString("<span style='color:%1'>━</span> Training &nbsp; <span style='color:%2'>┄</span> Validation").arg(Theme::accentPrimary(),Theme::statusSuccess()):QString("<span style='color:%1'>━</span> Measured values").arg(Theme::accentPrimary()));
    for (auto *icon : findChildren<QLabel *>()) {
        const auto name=icon->property("trainingIcon").toString(); if (name.isEmpty()) continue;
        icon->setPixmap(Theme::iconPixmap(name,QColor(name=="layers"?Theme::accentLabel():name=="database"?Theme::textMuted():Theme::textSecondary()),name=="database"?14:name=="layers"?18:16,devicePixelRatioF()));
    }
    for (auto *button : findChildren<QPushButton *>()) {
        const auto name=button->property("themeIcon").toString(); if (name.isEmpty()) continue;
        button->setIcon(Theme::coloredIcon(name,QColor(button->property("themeIconTone")=="accentText"?Theme::accentText():Theme::textSecondary()),name=="square"?13:name=="plus"?14:16));
    }
}

void TrainingPanel::wireScrolling(QWidget *root) {
    for (auto *area : root->findChildren<QAbstractScrollArea *>()) {
        area->installEventFilter(this); area->viewport()->installEventFilter(this);
        // The run view, inspector and comparison scroll like pages (floating bar); boxes inside them are transient.
        if (area==m_runScroll || area==m_inspectorScroll || area->objectName()=="trainingCompareView" || area->property("scrollWired").toBool()) continue;
        area->setProperty("transientScroll",true); area->setProperty("scrollWired",true);
        auto *idle=new QTimer(area); idle->setObjectName("scrollIdleTimer"); idle->setSingleShot(true); idle->setInterval(850);
        for (auto *bar : {area->verticalScrollBar(),area->horizontalScrollBar()}) {
            bar->setProperty("innerScroll",true); bar->setProperty("scrollActive",false); bar->installEventFilter(this);
            bar->style()->unpolish(bar); bar->style()->polish(bar);
            connect(idle,&QTimer::timeout,bar,[bar,idle] {
                if (bar->isSliderDown()) { idle->start(); return; }
                bar->setProperty("scrollActive",false); bar->style()->unpolish(bar); bar->style()->polish(bar); bar->update();
            });
        }
    }
    for (auto *combo : root->findChildren<QComboBox *>()) { combo->setFocusPolicy(Qt::StrongFocus); combo->installEventFilter(this); }
    for (auto *spin : root->findChildren<QAbstractSpinBox *>()) { spin->setFocusPolicy(Qt::StrongFocus); spin->installEventFilter(this); }
}

bool TrainingPanel::eventFilter(QObject *watched,QEvent *event) {
    if (watched==m_runDialog && (event->type()==QEvent::DragEnter || event->type()==QEvent::Drop)) {
        auto *drop=static_cast<QDropEvent *>(event);
        const auto urls=drop->mimeData()->urls();
        const bool dataset=urls.size()==1 && urls.first().isLocalFile() && DatasetImportDialog::isDatasetFile(urls.first().toLocalFile());
        if (!dataset) return BasePanel::eventFilter(watched,event);
        drop->acceptProposedAction();
        if (event->type()==QEvent::Drop) openDatasetImport(0,urls.first().toLocalFile());
        return true;
    }
    if (watched==m_runs && event->type()==QEvent::KeyPress) {
        // Up and Down step over the Running / Finished headings and hidden rows.
        const int key=static_cast<QKeyEvent *>(event)->key();
        if (key==Qt::Key_Up || key==Qt::Key_Down) {
            const int step=key==Qt::Key_Down?1:-1;
            for (int row=m_runs->currentRow()+step;row>=0 && row<m_runs->count();row+=step) {
                auto *item=m_runs->item(row);
                if (item->isHidden() || item->data(Qt::UserRole).toString().isEmpty()) continue;
                m_runs->setCurrentRow(row); break;
            }
            return true;
        }
    }
    auto *widget=qobject_cast<QWidget *>(watched); if (!widget) return BasePanel::eventFilter(watched,event);
    QAbstractScrollArea *area=nullptr;
    for (auto *parent=widget;parent;parent=parent->parentWidget()) {
        if ((area=qobject_cast<QAbstractScrollArea *>(parent))) break;
    }
    const int scrollKey=event->type()==QEvent::KeyPress?static_cast<QKeyEvent *>(event)->key():0;
    const bool keyboardScroll=scrollKey==Qt::Key_Up || scrollKey==Qt::Key_Down || scrollKey==Qt::Key_Left ||
        scrollKey==Qt::Key_Right || scrollKey==Qt::Key_PageUp || scrollKey==Qt::Key_PageDown || scrollKey==Qt::Key_Home || scrollKey==Qt::Key_End;
    const bool scrolling=event->type()==QEvent::Wheel ||
        (keyboardScroll && area && (widget==area || widget==area->viewport() || qobject_cast<QScrollBar *>(widget))) ||
        (qobject_cast<QScrollBar *>(widget) && event->type()==QEvent::MouseButtonPress);
    if (scrolling && area && area->property("transientScroll").toBool()) {
        for (auto *bar : {area->verticalScrollBar(),area->horizontalScrollBar()}) {
            if (!bar->property("scrollActive").toBool()) {
                bar->setProperty("scrollActive",true); bar->style()->unpolish(bar); bar->style()->polish(bar); bar->update();
            }
        }
        area->findChild<QTimer *>("scrollIdleTimer")->start();
    }
    if (event->type()!=QEvent::Wheel) return BasePanel::eventFilter(watched,event);
    auto *wheel=static_cast<QWheelEvent *>(event);
    const auto delta=wheel->pixelDelta().isNull()?wheel->angleDelta():wheel->pixelDelta();
    if (delta.isNull()) return BasePanel::eventFilter(watched,event);
    auto *combo=qobject_cast<QComboBox *>(widget); auto *spin=qobject_cast<QAbstractSpinBox *>(widget);
    if (combo || spin) {
        if (wheel->modifiers()!=Qt::NoModifier || widget->hasFocus() || (combo && combo->view()->isVisible()) || !area) return BasePanel::eventFilter(watched,event);
        QWheelEvent forwarded(area->viewport()->mapFromGlobal(wheel->globalPosition().toPoint()),wheel->globalPosition(),
            wheel->pixelDelta(),wheel->angleDelta(),wheel->buttons(),wheel->modifiers(),wheel->phase(),wheel->inverted(),wheel->source());
        QApplication::sendEvent(area->viewport(),&forwarded); wheel->accept(); return true;
    }
    if (area && area->property("transientScroll").toBool() && !(wheel->modifiers() & Qt::ControlModifier)) {
        const bool horizontal=std::abs(delta.x())>std::abs(delta.y()) || (wheel->modifiers() & Qt::ShiftModifier);
        const auto *bar=horizontal?area->horizontalScrollBar():area->verticalScrollBar();
        const int direction=horizontal && delta.x()!=0?delta.x():delta.y();
        // A box owns its scroll gesture even at its limits; the page stays still.
        if ((direction<0 && bar->value()>=bar->maximum()) || (direction>0 && bar->value()<=bar->minimum())) {
            wheel->accept(); return true;
        }
    }
    return BasePanel::eventFilter(watched,event);
}

void TrainingPanel::addRunEvent(const QString &message,const QString &level,const QString &jobId,const QString &key,const QString &timestamp) {
    const auto id=jobId.isEmpty()?m_jobId:jobId; if (id.isEmpty() || message.trimmed().isEmpty()) return;
    const auto time=timestamp.isNull()?QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs):timestamp;
    const auto identity=key.isEmpty()?time+":"+level+":"+message:key;
    auto &keys=m_jobEventKeys[id]; if (keys.contains(identity)) return;
    keys.insert(identity); auto &entries=m_jobEvents[id];
    entries.append(QJsonObject{{"key",identity},{"time",time},{"level",level},{"message",message}});
    while (entries.size()>2000) { keys.remove(entries.first().toObject()["key"].toString()); entries.removeAt(0); }
    if (!m_batchEvents && id==m_displayedJob.value("id").toString()) renderEventLog();
}

void TrainingPanel::recordJobEvents(const QJsonObject &job) {
    const auto id=job["id"].toString(); if (id.isEmpty()) { renderEventLog(); return; }
    m_batchEvents=true;
    const auto started=QDateTime::fromString(job["started_at"].toString(),Qt::ISODate);
    if (started.isValid()) addRunEvent("Training started · "+modelName(job["base_model"].toString()),"info",id,"started",job["started_at"].toString());
    for (const auto &value : job["history"].toArray()) {
        const auto row=value.toObject(); const auto step=row["step"];
        if (!step.isDouble() || !std::isfinite(step.toDouble()) || step.toDouble()<0) continue;
        QStringList values,fields;
        for (const auto &metric : {qMakePair(QString("loss"),QString("Loss")),qMakePair(QString("eval_loss"),QString("Validation")),
                qMakePair(QString("learning_rate"),QString("LR")),qMakePair(QString("grad_norm"),QString("Gradient"))}) {
            if (!row[metric.first].isDouble() || !std::isfinite(row[metric.first].toDouble())) continue;
            fields << metric.first; values << metric.second+" "+QString::number(row[metric.first].toDouble(),'g',6);
        }
        if (values.isEmpty()) continue;
        QString timestamp=QStringLiteral(""); const double elapsed=row["elapsed_seconds"].toDouble(-1);
        if (started.isValid() && std::isfinite(elapsed) && elapsed>=0 && elapsed<1e10) timestamp=started.addMSecs(qRound64(elapsed*1000)).toString(Qt::ISODateWithMs);
        const auto number=QString::number(step.toDouble(),'g',15);
        addRunEvent("Step "+number+" · "+values.join(" · "),row["eval_loss"].isDouble()?"success":"info",id,"sample:"+number+":"+fields.join(','),timestamp);
    }
    const auto state=job["status"].toString();
    if (state=="done" || state=="error" || state=="cancelled") {
        const auto message=job["message"].toString();
        addRunEvent(message.isEmpty()?(state=="done"?"Training completed":state=="cancelled"?"Training stopped":"Training failed"):message,
            state=="done"?"success":state=="error"?"error":"warn",id,"state:"+state,job["finished_at"].toString(QStringLiteral("")));
    }
    m_batchEvents=false; renderEventLog();
}

void TrainingPanel::renderEventLog() {
    if (!m_log) return;
    const auto id=m_displayedJob.value("id").toString(); const auto entries=m_jobEvents.value(id);
    m_log->setAccessibleDescription("Events for "+m_displayedJob.value("name").toString());
    const auto filter=m_logSearch->text().trimmed(); QStringList lines;
    for (const auto &value : entries) {
        const auto row=value.toObject(); const auto message=row["message"].toString(),level=row["level"].toString();
        if (!filter.isEmpty() && !message.contains(filter,Qt::CaseInsensitive) && !level.contains(filter,Qt::CaseInsensitive)) continue;
        const auto time=QDateTime::fromString(row["time"].toString(),Qt::ISODateWithMs);
        lines << (time.isValid()?time.toLocalTime().toString("HH:mm:ss"):"--:--:--")+"  "+("["+level.toUpper()+"]").leftJustified(9)+" "+message;
    }
    m_logCount->setText(filter.isEmpty()?QString("%1 events").arg(entries.size()):QString("%1 / %2 events").arg(lines.size()).arg(entries.size()));
    m_logCount->setToolTip("Recorded measurements and events for the selected experiment.");
    m_logCopy->setEnabled(!lines.isEmpty());
    m_log->setPlaceholderText(!filter.isEmpty()?"No events match this filter.":"Events for this experiment will appear here.");
    const auto text=lines.join('\n'); const bool sameJob=m_renderedLogJob==id;
    if (sameJob && text==m_renderedLogText) return;
    const auto cursor=m_log->textCursor(); const int anchor=cursor.anchor(),position=cursor.position();
    const int vertical=m_log->verticalScrollBar()->value(),horizontal=m_log->horizontalScrollBar()->value();
    m_renderingLog=true; m_log->setPlainText(text);
    if (sameJob) {
        auto restored=m_log->textCursor(); const int end=qMax(0,m_log->document()->characterCount()-1);
        restored.setPosition(qMin(anchor,end)); restored.setPosition(qMin(position,end),QTextCursor::KeepAnchor); m_log->setTextCursor(restored);
        m_log->horizontalScrollBar()->setValue(horizontal);
    }
    m_log->verticalScrollBar()->setValue(m_logFollow->isChecked()?m_log->verticalScrollBar()->maximum():sameJob?vertical:0);
    m_renderingLog=false; m_previousLogScroll=m_log->verticalScrollBar()->value();
    m_renderedLogJob=id; m_renderedLogText=text;
}
