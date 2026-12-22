#include "panels/homepanel.h"

#include "appstate.h"
#include "backend_client.h"
#include "panels/blueprintpreview.h"
#include "panels/chatstore.h"
#include "panels/greeting.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/uikit.h"
#include "widgets/busydots.h"
#include "widgets/button.h"
#include "widgets/chathistorylist.h"
#include "widgets/progressbar.h"

#include <QDir>
#include <QFrame>
#include <QStyle>
#include <QButtonGroup>
#include <QGridLayout>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <utility>
#include <QBoxLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTime>
#include <QVBoxLayout>

namespace {

constexpr int kColumnWidth = 1600;   // Home grows with the window up to this, then centres
constexpr int kMachineWidth = 300;
constexpr int kStackBelow = 860;      // panel width under which This machine moves below Recent activity
constexpr int kActivityRows = 6;      // at least this many rows; a taller window shows more
constexpr int kActivityKept = 30;     // rows kept to fill a tall window
constexpr int kRowHeight = 40;
constexpr int kCardColumns = 3;       // Continue cards: three to a row (a fourth wraps), so Home fits a 1024px window

// A one-line label that shows as much of its text as fits, ending in "…", with the whole text as its tooltip.
class ElideLabel : public QLabel {
public:
    explicit ElideLabel(const QString &objectName, QWidget *parent, Qt::TextElideMode mode = Qt::ElideRight)
        : QLabel(parent), m_mode(mode) {
        setObjectName(objectName);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setMinimumWidth(24);
    }
    void setFullText(const QString &text) {
        if (text == m_full && !this->text().isEmpty()) return;
        m_full = text;
        refit();
    }
    QSize sizeHint() const override {
        const QSize hint = QLabel::sizeHint();
        return {fontMetrics().horizontalAdvance(m_full) + 2, hint.height()};
    }

protected:
    void resizeEvent(QResizeEvent *event) override {
        QLabel::resizeEvent(event);
        refit();
    }
    void changeEvent(QEvent *event) override {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) refit();
    }

private:
    void refit() {
        const QString shown = fontMetrics().elidedText(m_full, m_mode, qMax(0, width()));
        if (shown != text()) setText(shown);
        setToolTip(shown == m_full ? QString() : m_full);
    }
    QString m_full;
    Qt::TextElideMode m_mode;
};

// A Continue card's footer: parts split by " · ", numbers marked with mono() drawn in the mono font
// (H5, H7). Parts that do not fit are dropped from the end; the full reading stays in the tooltip and
// the accessible name.
QString mono(const QString &value) { return QChar(0x1) + value + QChar(0x2); }

class FooterLabel : public QLabel {
public:
    explicit FooterLabel(QWidget *parent) : QLabel(parent) {
        setObjectName("homeCardFooter");
        setTextFormat(Qt::RichText);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setMinimumWidth(24);
    }
    void setParts(const QString &marked) {
        if (marked == m_marked && !text().isEmpty()) return;
        m_marked = marked;
        QString plain = marked;
        plain.remove(QChar(0x1)).remove(QChar(0x2));
        setAccessibleName(plain);
        refit();
    }

protected:
    void resizeEvent(QResizeEvent *event) override { QLabel::resizeEvent(event); refit(); }
    void changeEvent(QEvent *event) override {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) refit();
    }

private:
    void refit() {
        QFont monoFont(Theme::monoFont());
        monoFont.setPixelSize(qMax(9, font().pixelSize() > 0 ? font().pixelSize() - 1 : 11));
        const QFontMetrics body(font()), digits(monoFont);
        const QString gap = QStringLiteral("\u00a0\u00a0\u00a0");
        QString html;
        int used = 0;
        bool cut = false;
        for (const QString &part : m_marked.split(QStringLiteral(" · "), Qt::SkipEmptyParts)) {
            int width = used ? body.horizontalAdvance(gap) : 0;
            QString piece;
            for (const QString &chunk : part.split(QChar(0x1))) {
                const QString monoText = chunk.section(QChar(0x2), 0, 0), rest = chunk.section(QChar(0x2), 1);
                if (chunk.contains(QChar(0x2))) {
                    width += digits.horizontalAdvance(monoText);
                    piece += QString("<span style=\"font-family:'%1'; font-size:%2px\">%3</span>")
                                 .arg(monoFont.family()).arg(monoFont.pixelSize()).arg(monoText.toHtmlEscaped());
                }
                const QString words = chunk.contains(QChar(0x2)) ? rest : chunk;
                width += body.horizontalAdvance(words);
                piece += words.toHtmlEscaped();
            }
            if (used && used + width > this->width()) { cut = true; break; }
            html += (used ? gap : QString()) + piece;
            used += width;
        }
        if (html != text()) setText(html);
        setToolTip(cut ? accessibleName() : QString());
    }
    QString m_marked;
};

// Time left from the steps done so far: "1m 27s left"; empty before the first step or without a start time.
QString timeLeft(const QJsonObject &job) {
    const int done = job.value("current_step").toInt(), total = job.value("total_steps").toInt();
    const QDateTime started = QDateTime::fromString(job.value("started_at").toString(), Qt::ISODate);
    if (done <= 0 || total <= done || !started.isValid()) return {};
    const double elapsed = started.msecsTo(QDateTime::currentDateTimeUtc()) / 1000.0;
    if (elapsed <= 0) return {};
    const int left = int(elapsed * (total - done) / done);
    if (left >= 3600) return QString("%1h %2m left").arg(left / 3600).arg(left % 3600 / 60);
    if (left >= 60) return QString("%1m %2s left").arg(left / 60).arg(left % 60);
    return QString("%1s left").arg(left);
}

// A Continue card: a keyboard button laid out like a card. QPushButton's own size hints ignore a child
// layout, so a card added while Home is on screen would be squeezed to a button's height.
class CardButton : public QPushButton {
public:
    using QPushButton::QPushButton;
    QSize sizeHint() const override { return layout() ? layout()->sizeHint() : QPushButton::sizeHint(); }
    QSize minimumSizeHint() const override { return layout() ? layout()->minimumSize() : QPushButton::minimumSizeHint(); }
    bool hasHeightForWidth() const override { return layout() && layout()->hasHeightForWidth(); }
    int heightForWidth(int width) const override { return layout() ? layout()->totalHeightForWidth(width) : QPushButton::heightForWidth(width); }
};

QLabel *label(const QString &text, const QString &objectName, QWidget *parent) {
    auto *result = new QLabel(text, parent);
    result->setObjectName(objectName);
    return result;
}

// "2h ago", "now", "Dec 12": the sidebar's short age, read as a phrase.
QString ageText(const QDateTime &when) {
    if (!when.isValid()) return {};
    const QString age = ChatHistoryList::relativeAge(when, QDateTime::currentDateTime());
    const bool unit = !age.isEmpty() && age.back().isLetter() && age.front().isDigit();
    return unit ? age + " ago" : age;
}

QString shortPath(const QString &path) {
    const QString home = QDir::homePath();
    if (!home.isEmpty() && (path == home || path.startsWith(home + '/'))) return "~" + path.mid(home.size());
    return QDir::toNativeSeparators(path);
}

void setTone(QLabel *target, const QString &tone) {
    if (target->property("tone").toString() == tone) return;
    target->setProperty("tone", tone);
    target->style()->unpolish(target);
    target->style()->polish(target);
}

// One meter row of "This machine": a caption and value over a determinate bar.
QWidget *meterRow(const QString &caption, QLabel **value, ProgressBar **bar, QWidget *parent) {
    auto *row = new QWidget(parent);
    auto *layout = new QVBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    auto *line = new QHBoxLayout;
    line->setSpacing(8);
    line->addWidget(label(caption, "homeMeterCaption", row));
    line->addStretch();
    *value = label({}, "homeMeterValue", row);
    line->addWidget(*value);
    layout->addLayout(line);
    *bar = new ProgressBar(row);
    (*bar)->setObjectName("homeMeter");
    (*bar)->setTextVisible(false);
    (*bar)->setRange(0, 100);
    (*bar)->setFixedHeight(5);
    layout->addWidget(*bar);
    return row;
}

// The training card's loss curve: a quiet line, no axes. Reduced motion changes nothing (it does not animate).
class LossSparkline : public QWidget {
public:
    explicit LossSparkline(QWidget *parent) : QWidget(parent) {
        setObjectName("homeLossChart");
        setFixedHeight(30);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    void setHistory(const QJsonArray &history) {
        m_points.clear();
        m_eval.clear();
        for (const auto &value : history) {
            const auto row = value.toObject();
            if (row["step"].isDouble() && row["loss"].isDouble()) m_points.append({row["step"].toDouble(), row["loss"].toDouble()});
            if (row["step"].isDouble() && row["eval_loss"].isDouble()) m_eval.append({row["step"].toDouble(), row["eval_loss"].toDouble()});
        }
        setProperty("evalPoints", int(m_eval.size()));
        update();
    }
    int count() const { return int(m_points.size()); }

protected:
    void paintEvent(QPaintEvent *) override {
        if (m_points.size() < 2) return;
        double minX = m_points.first().x(), maxX = minX, minY = m_points.first().y(), maxY = minY;
        for (const auto &point : m_points + m_eval) {
            minX = qMin(minX, point.x()); maxX = qMax(maxX, point.x());
            minY = qMin(minY, point.y()); maxY = qMax(maxY, point.y());
        }
        const QRectF area = QRectF(rect()).adjusted(1, 3, -1, -3);
        const auto pathOf = [&](const QList<QPointF> &points) {
            QPainterPath path;
            for (int i = 0; i < points.size(); ++i) {
                const double x = area.left() + (maxX > minX ? (points[i].x() - minX) / (maxX - minX) : 0) * area.width();
                const double y = area.top() + (maxY > minY ? (maxY - points[i].y()) / (maxY - minY) : 0.5) * area.height();
                i ? path.lineTo(x, y) : path.moveTo(x, y);
            }
            return path;
        };
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor(Theme::accentPrimary()), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(pathOf(m_points));
        if (m_eval.size() >= 2) {   // H5: validation loss as a dashed line on the same scale
            painter.setPen(QPen(QColor(Theme::comparisonSeries()), 1.4, Qt::DashLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(pathOf(m_eval));
        }
    }

private:
    QList<QPointF> m_points;
    QList<QPointF> m_eval;
};

// "Q4_K_M" from "Llama-3.2-3B-Instruct-Q4_K_M.gguf"; empty when the file names no quantization.
QString variantOf(const QString &file) {
    static const QRegularExpression variant(QStringLiteral("(?:^|[-_.])((?:I?Q\\d[A-Z0-9_]*?)|BF16|F16|F32)(?:\\.gguf)?$"),
                                            QRegularExpression::CaseInsensitiveOption);
    const auto match = variant.match(file);
    return match.hasMatch() ? match.captured(1).toUpper() : QString();
}

// "1.2 / 2.0 GB": both sides in the total's unit, one decimal (H7).
QString downloadPair(double done, double total) {
    const bool gb = total >= 1e9;
    const double unit = gb ? 1e9 : 1e6;
    return QString("%1 / %2 %3").arg(QString::number(done / unit, 'f', 1), QString::number(total / unit, 'f', 1), gb ? "GB" : "MB");
}

QString minutesLeft(double seconds) {
    if (seconds < 0) return {};
    return QString("~%1 min").arg(qMax(1, int(std::ceil(seconds / 60.0))));
}

QString shortModel(const QString &ref) {
    const QString name = ref.section('/', -1);
    return name.isEmpty() ? ref : name;
}

QString toneOf(const QString &status) {
    const QString s = status.toLower();
    if (s == "done" || s == "completed" || s == "succeeded") return "ok";
    if (s == "error" || s == "failed" || s == "cancelled") return "error";
    if (s == "running" || s == "queued" || s == "starting") return "live";
    return {};
}

}  // namespace

HomePanel::HomePanel(BackendClient *client, AppState *state, QWidget *parent)
    : BasePanel("Home", parent, true), m_client(client), m_state(state) {
    setObjectName("homePanel");
    m_hour = [] { return QTime::currentTime().hour(); };

    // A centred column, at most kColumnWidth wide.
    auto *centre = new QHBoxLayout;
    centre->setContentsMargins(0, 0, 0, 0);
    centre->addStretch(1);
    auto *column = new QWidget(this);
    column->setObjectName("homeColumn");
    column->setMaximumWidth(kColumnWidth);
    centre->addWidget(column, 100);
    centre->addStretch(1);
    contentLayout()->addLayout(centre);
    contentLayout()->addStretch(1);
    auto *page = new QVBoxLayout(column);
    page->setContentsMargins(8, 10, 8, 8);
    page->setSpacing(22);

    // Greeting, summary and quick actions.
    auto *header = new QHBoxLayout;
    header->setSpacing(24);
    auto *greeting = new QVBoxLayout;
    greeting->setSpacing(6);
    m_greeting = label({}, "homeGreeting", column);
    m_greeting->setAccessibleName("Greeting");
    m_greeting->setWordWrap(true);   // a long name wraps instead of widening Home past a 1024px window
    m_summary = label({}, "homeSummary", column);
    m_summary->setWordWrap(true);
    greeting->addWidget(m_greeting);
    greeting->addWidget(m_summary);
    header->addLayout(greeting, 1);
    auto *actions = new QWidget(column);
    actions->setObjectName("homeActions");
    auto *actionRow = new QHBoxLayout(actions);
    actionRow->setContentsMargins(0, 0, 0, 0);
    actionRow->setSpacing(8);
    const auto action = [&](const QString &text, const QString &icon, void (HomePanel::*signal)()) {
        auto *button = new Button(text, actions);
        button->setObjectName("homeAction");
        // H13: outlined, unfilled, with an accent icon (applyIcons).
        button->setFlat(true);
        button->setProperty("outlined", true);
        button->setProperty("homeIcon", icon);
        connect(button, &QPushButton::clicked, this, signal);
        actionRow->addWidget(button);
    };
    action("New training run", "chart-line", &HomePanel::newRunRequested);
    action("Find a model", "search", &HomePanel::findModelRequested);
    action("New blueprint project", "workflow", &HomePanel::newBlueprintProjectRequested);
    header->addWidget(actions, 0, Qt::AlignBottom);
    page->addLayout(header);

    // The prompt: what it offers depends on the model state.
    m_promptBox = new QFrame(column);
    m_promptBox->setObjectName("homePromptBox");
    auto *box = new QVBoxLayout(m_promptBox);
    box->setContentsMargins(16, 14, 12, 12);
    box->setSpacing(12);
    m_prompt = new QLineEdit(m_promptBox);
    m_prompt->setObjectName("homePrompt");
    m_prompt->setAccessibleName("Ask the loaded model");
    box->addWidget(m_prompt);
    m_loading = new BusyMessage(m_promptBox);
    m_loading->setObjectName("homeLoading");
    box->addWidget(m_loading);
    m_promptError = label({}, "homePromptError", m_promptBox);
    m_promptError->setWordWrap(true);
    box->addWidget(m_promptError);
    auto *promptActions = new QHBoxLayout;
    promptActions->setSpacing(8);
    m_loadModel = new Button(m_promptBox);
    m_loadModel->setObjectName("homeLoadModel");
    m_loadModel->setProperty("homeIcon", "box");
    promptActions->addWidget(m_loadModel);
    // H12: a + before the mode switch adds files; the chat it opens carries them.
    m_attach = new Button(m_promptBox);
    m_attach->setObjectName("homeAttach");
    m_attach->setFlat(true);
    m_attach->setProperty("homeIcon", "plus");
    m_attach->setFixedSize(30, 30);
    m_attach->setAccessibleName("Add files");
    m_attach->setToolTip("Add files to a new chat");
    connect(m_attach, &QPushButton::clicked, this, &HomePanel::attachRequested);
    promptActions->addWidget(m_attach);
    // Chat or Tool mode, as in Chat's own composer; the choice decides what Enter starts.
    auto *modes = new QButtonGroup(m_promptBox);
    for (const QString &text : {QString("Chat"), QString("Tool mode")}) {
        auto *mode = new QPushButton(text, m_promptBox);
        mode->setObjectName("homeMode");
        mode->setCheckable(true);
        mode->setCursor(Qt::PointingHandCursor);
        modes->addButton(mode);
        promptActions->addWidget(mode);
        (text == "Chat" ? m_chatMode : m_toolMode) = mode;
    }
    m_chatMode->setChecked(true);
    m_toolMode->setToolTip("Let the model use tools, asking before each action");
    promptActions->addStretch();
    m_send = new Button(m_promptBox);
    m_send->setObjectName("homeSend");
    m_send->setProperty("primary", true);   // H11: Button paints the accent fill itself
    m_send->setAccessibleName("Start a chat with this message");
    m_send->setToolTip("Start a chat with this message");
    promptActions->addWidget(m_send);
    box->addLayout(promptActions);
    page->addWidget(m_promptBox);
    const auto submit = [this] {
        const QString text = m_prompt->text().trimmed();
        if (text.isEmpty() || !m_prompt->isEnabled()) return;
        m_prompt->clear();
        emit promptSubmitted(text, m_toolMode->isChecked());
    };
    connect(m_prompt, &QLineEdit::returnPressed, this, submit);
    connect(m_send, &QPushButton::clicked, this, submit);
    // The send button is ready whenever the prompt is (an empty prompt still starts nothing).
    connect(m_prompt, &QLineEdit::textChanged, this, [this] { m_send->setEnabled(m_prompt->isEnabled()); });
    connect(m_loadModel, &QPushButton::clicked, this, [this] {
        const bool failed = m_state && m_state->model() == AppState::Model::Failed;
        emit loadModelRequested(failed ? QString() : m_lastModelId);
    });

    // Continue: one card per piece of work that applies, never placeholders.
    m_continue = new QWidget(column);
    m_continue->setObjectName("homeContinue");
    auto *continueLayout = new QVBoxLayout(m_continue);
    continueLayout->setContentsMargins(0, 0, 0, 0);
    continueLayout->setSpacing(10);
    continueLayout->addWidget(UiKit::eyebrow("Continue", m_continue));
    m_continueGrid = new QGridLayout;
    m_continueGrid->setSpacing(12);
    for (int i = 0; i < kCardColumns; ++i) m_continueGrid->setColumnStretch(i, 1);
    continueLayout->addLayout(m_continueGrid);
    page->addWidget(m_continue);

    // Recent activity beside this machine.
    auto *lower = new QBoxLayout(QBoxLayout::LeftToRight);
    lower->setSpacing(12);
    m_lower = lower;
    m_activitySection = new QFrame(column);
    m_activitySection->setObjectName("homeActivity");
    auto *activity = new QVBoxLayout(m_activitySection);
    activity->setContentsMargins(0, 0, 0, 6);
    activity->setSpacing(0);
    auto *activityHead = new QHBoxLayout;
    activityHead->setContentsMargins(14, 0, 10, 0);
    activityHead->setSpacing(2);
    auto *headWidget = new QWidget(m_activitySection);
    headWidget->setFixedHeight(40);
    headWidget->setLayout(activityHead);
    activityHead->addWidget(label("Recent activity", "homeCardHeading", headWidget));
    activityHead->addStretch();
    auto *filters = new QButtonGroup(headWidget);
    for (const auto &[text, key] : {std::pair{"All", "all"}, {"Chats", "chat"}, {"Runs", "run"}, {"Models", "model"}}) {
        auto *filter = new QPushButton(text, headWidget);
        filter->setObjectName("homeActivityFilter");
        filter->setCheckable(true);
        filter->setChecked(QString(key) == m_filter);
        filter->setCursor(Qt::PointingHandCursor);
        filters->addButton(filter);
        activityHead->addWidget(filter);
        connect(filter, &QPushButton::clicked, this, [this, key = QString(key)] {
            m_filter = key;
            renderActivity();
        });
    }
    activity->addWidget(headWidget);
    // Column headings, on the same grid as the rows.
    auto *columns = new QWidget(m_activitySection);
    columns->setObjectName("homeActivityColumns");
    columns->setFixedHeight(28);
    auto *columnLayout = new QHBoxLayout(columns);
    columnLayout->setContentsMargins(14, 0, 14, 0);
    columnLayout->setSpacing(12);
    auto *dotSpace = new QWidget(columns);   // the rows' status dot (a spacer item would get no spacing after it)
    dotSpace->setFixedSize(8, 8);
    columnLayout->addWidget(dotSpace);
    const auto heading = [&](const QString &text, int width, Qt::Alignment align) {
        auto *title = label(text, "homeActivityHeader", columns);
        UiKit::makeEyebrow(title);
        title->setAlignment(align | Qt::AlignVCenter);
        if (width > 0) title->setFixedWidth(width);
        columnLayout->addWidget(title, width > 0 ? 0 : 1);
    };
    heading("Name", 0, Qt::AlignLeft);
    heading("Kind", 110, Qt::AlignLeft);
    heading("Model", 130, Qt::AlignLeft);
    heading("When", 80, Qt::AlignRight);
    activity->addWidget(columns);
    m_activityRows = new QVBoxLayout;
    m_activityRows->setSpacing(0);
    activity->addLayout(m_activityRows);
    lower->addWidget(m_activitySection, 1, Qt::AlignTop);

    m_machine = new QFrame(column);
    m_machine->setObjectName("homeMachine");
    auto *machine = new QVBoxLayout(m_machine);
    machine->setContentsMargins(16, 12, 16, 14);
    machine->setSpacing(12);
    auto *machineHead = new QHBoxLayout;
    machineHead->addWidget(label("This machine", "homeCardHeading", m_machine));
    machineHead->addStretch();
    // H10: a compact badge for the accelerator ("CUDA"), the full device name in its tooltip.
    m_device = UiKit::badge({}, "muted", m_machine);
    machineHead->addStretch(1);
    machineHead->addWidget(m_device);
    machine->addLayout(machineHead);
    m_tiles = new QWidget(m_machine);
    auto *tiles = new QHBoxLayout(m_tiles);
    tiles->setContentsMargins(0, 0, 0, 0);
    tiles->setSpacing(8);
    const QStringList tileNames{"Models", "Adapters", "Knowledge"};
    for (int i = 0; i < 3; ++i) {
        auto *tile = new QFrame(m_tiles);
        tile->setObjectName("homeMachineTile");
        auto *tileLayout = new QVBoxLayout(tile);
        tileLayout->setContentsMargins(10, 8, 10, 8);
        tileLayout->setSpacing(2);
        m_machineValues[i] = label({}, "homeMachineValue", tile);
        tileLayout->addWidget(m_machineValues[i]);
        tileLayout->addWidget(label(tileNames[i], "homeMachineName", tile));
        tiles->addWidget(tile, 1);
    }
    machine->addWidget(m_tiles);
    m_vramRow = meterRow("VRAM", &m_vramText, &m_vramBar, m_machine);
    machine->addWidget(m_vramRow);
    m_storageRow = meterRow("Model storage", &m_storageText, &m_storageBar, m_machine);
    machine->addWidget(m_storageRow);
    m_folderRow = new QFrame(m_machine);
    m_folderRow->setObjectName("homeFolderRow");
    auto *folder = new QHBoxLayout(m_folderRow);
    folder->setContentsMargins(0, 8, 0, 0);
    folder->setSpacing(12);
    folder->addWidget(label("Data folder", "homeMeterCaption", m_folderRow));
    m_folderText = new ElideLabel("homeFolder", m_folderRow, Qt::ElideMiddle);
    m_folderText->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    folder->addWidget(m_folderText, 1);
    machine->addWidget(m_folderRow);
    lower->addWidget(m_machine, 0, Qt::AlignTop);
    page->addLayout(lower);

    if (m_state) connect(m_state, &AppState::changed, this, &HomePanel::renderState);
    applyIcons();
    render();
}

void HomePanel::applyIcons() {
    for (auto *button : findChildren<QPushButton *>()) {
        const QString name = button->property("homeIcon").toString();
        const bool accent = button->objectName() == "homeAction";
        if (!name.isEmpty()) button->setIcon(Theme::coloredIcon(name, QColor(accent ? Theme::accentPrimary() : Theme::textSecondary()), 16));
    }
    // The send arrow sits on the accent fill; disabled, on the inset fill.
    QIcon send = Theme::coloredIcon("arrow-up", QColor(Theme::accentText()), 16);
    send.addPixmap(Theme::coloredIcon("arrow-up", QColor(Theme::textMuted()), 16).pixmap(16, 16), QIcon::Disabled);
    m_send->setIcon(send);
    m_send->setIconSize(QSize(16, 16));
}

void HomePanel::changeEvent(QEvent *event) {
    BasePanel::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) applyIcons();
}

void HomePanel::setChatStore(ChatStore *store) {
    if (m_store) disconnect(m_store, nullptr, this, nullptr);
    m_store = store;
    if (store) connect(store, &ChatStore::changed, this, [this] { renderContinue(); renderActivity(); });
    renderContinue();
    renderActivity();
}

void HomePanel::setLastModel(const QString &id, const QString &label) {
    if (id == m_lastModelId && label == m_lastModelLabel) return;
    m_lastModelId = id;
    m_lastModelLabel = label;
    renderPrompt();
}

void HomePanel::setBlueprintRuns(const QJsonArray &runs) {
    if (runs == m_runs) return;
    m_runs = runs;
    const QJsonObject run = runs.isEmpty() ? QJsonObject{} : runs.first().toObject();
    if (run != m_lastRun) {
        m_lastRun = run;
        renderContinue();
    }
    renderActivity();
}
void HomePanel::setTrainingJob(const QJsonObject &job) {
    if (job == m_job) return;
    m_job = job;
    renderContinue();
}

void HomePanel::setDownloadDetail(const QJsonObject &detail) {
    if (detail == m_download) return;
    m_download = detail;
    renderContinue();
}

void HomePanel::applyTrainingJobs(const QJsonArray &jobs) {
    if (jobs == m_jobs) return;
    m_jobs = jobs;
    renderActivity();
}

void HomePanel::setRecentActivity(const QList<ActivityEntry> &entries) {
    const auto shown = entries.mid(0, kActivityKept);
    if (shown == m_activity) return;
    m_activity = shown;
    renderActivity();
}

void HomePanel::setTelemetry(const QJsonObject &telemetry) {
    m_telemetry = telemetry;
    renderMachine();
}

void HomePanel::applyStats(const QJsonObject &stats) {
    m_stats = stats;
    renderMachine();
    emit statsChanged(stats);
}

void HomePanel::applyStorage(const QJsonObject &storage) {
    m_storage = storage;
    renderMachine();
    emit storageChanged(storage);
}

void HomePanel::refreshMachine() {
    if (!m_client || !m_client->isReady()) return;
    const QPointer<HomePanel> guard(this);
    if (!m_statsPending) {
        m_statsPending = true;
        m_client->get("/system/stats", [guard](int status, const QJsonDocument &doc) {
            if (!guard) return;
            guard->m_statsPending = false;
            if (status == 200 && doc.isObject()) guard->applyStats(doc.object());
        });
    }
    if (!m_jobsPending) {
        m_jobsPending = true;
        m_client->get("/training/jobs", [guard](int status, const QJsonDocument &doc) {
            if (!guard) return;
            guard->m_jobsPending = false;
            if (status == 200 && doc.isArray()) guard->applyTrainingJobs(doc.array());
        });
    }
    if (!m_storagePending && !(m_storageAge.isValid() && m_storageAge.elapsed() < 30000)) {
        m_storagePending = true;
        m_storageAge.start();
        m_client->get("/system/storage", [guard](int status, const QJsonDocument &doc) {
            if (!guard) return;
            guard->m_storagePending = false;
            if (status == 200 && doc.isObject()) guard->applyStorage(doc.object());
        });
    }
}

void HomePanel::setHourProviderForTest(std::function<int()> provider) {
    m_hour = provider ? std::move(provider) : std::function<int()>([] { return QTime::currentTime().hour(); });
    render();
}

QStringList HomePanel::continueCards() const { return m_cards; }

QString HomePanel::greetingText() const { return Greeting::variants(m_hour(), Greeting::userName()).first(); }

QString HomePanel::summaryText() const {
    QString model = "No model is loaded.";
    if (m_state) {
        const QString name = m_state->loadedModel().name;
        switch (m_state->model()) {
        case AppState::Model::Loading: model = QString("Loading %1…").arg(name); break;
        case AppState::Model::Loaded:
        case AppState::Model::Generating: model = QString("%1 is loaded.").arg(name); break;
        case AppState::Model::Failed: model = QString("%1 could not be loaded.").arg(name); break;
        case AppState::Model::None: break;
        }
    }
    int training = 0, downloads = 0;
    if (m_state)
        for (const auto &activity : m_state->activities()) {
            if (activity.kind == "training") ++training;
            else if (activity.kind == "download") ++downloads;
        }
    QStringList work;
    if (training) work << countOf(training, "run") + (training == 1 ? " is" : " are") + " training";
    if (downloads) work << countOf(downloads, "model") + (downloads == 1 ? " is" : " are") + " downloading";
    return work.isEmpty() ? model : model + " " + work.join(" and ") + ".";
}

void HomePanel::showEvent(QShowEvent *event) {
    BasePanel::showEvent(event);
    render();
    refreshMachine();
    scheduleRowFit();
}

void HomePanel::resizeEvent(QResizeEvent *event) {
    BasePanel::resizeEvent(event);
    // Too narrow for Recent activity and This machine side by side (a 1024px window): This machine goes under it,
    // so Home never scrolls sideways.
    const bool stack = width() < kStackBelow;
    if (stack != m_stacked) {
        m_stacked = stack;
        m_lower->setDirection(stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        render();
    }
    scheduleRowFit();
}

void HomePanel::scheduleRowFit() {
    if (m_rowFitPending) return;
    m_rowFitPending = true;
    QTimer::singleShot(0, this, [this] { m_rowFitPending = false; fitActivityRows(); });
}

// As many activity rows as the window has room for below the cards (never fewer than kActivityRows).
void HomePanel::fitActivityRows() {
    int limit = kActivityRows;
    auto *scroll = findChild<QScrollArea *>("cardScroll");
    if (scroll && scroll->widget() && m_activitySection->isVisible()) {
        const int top = m_activitySection->mapTo(scroll->widget(), QPoint(0, 0)).y();
        const int chrome = 40 + 28 + 6 + 28;   // heading, column titles, bottom padding, page margin
        limit = qMax(kActivityRows, (scroll->viewport()->height() - top - chrome) / kRowHeight);
    }
    if (limit == m_rowLimit) return;
    m_rowLimit = limit;
    renderActivity();
}

void HomePanel::render() {
    m_greeting->setText(greetingText());
    m_summary->setText(summaryText());
    renderPrompt();
    renderContinue();
    renderMachine();
    renderActivity();
}

void HomePanel::renderState() {
    m_summary->setText(summaryText());
    renderPrompt();
    renderContinue();
}

void HomePanel::renderPrompt() {
    using Model = AppState::Model;
    const bool ready = m_state && m_state->backend() == AppState::Backend::Ready;
    const Model model = m_state ? m_state->model() : Model::None;
    const QString name = m_state ? m_state->loadedModel().name : QString();
    QString placeholder, loadText, error;
    bool enabled = false, loading = false;
    if (!ready) {
        placeholder = "Waiting for the local service…";
    } else {
        switch (model) {
        case Model::None:
            placeholder = "Choose a model to start";
            loadText = m_lastModelId.isEmpty() ? "Choose a model" : "Load " + (m_lastModelLabel.isEmpty() ? m_lastModelId : m_lastModelLabel);
            break;
        case Model::Loading: loading = true; break;
        case Model::Loaded: placeholder = QString("Ask %1 anything. Enter starts a new chat.").arg(name); enabled = true; break;
        case Model::Generating: placeholder = QString("%1 is responding…").arg(name); break;
        case Model::Failed:
            placeholder = QString("%1 could not be loaded").arg(name);
            loadText = "Choose another model";
            error = m_state->modelError();
            break;
        }
    }
    m_prompt->setPlaceholderText(placeholder);
    m_prompt->setEnabled(enabled);
    m_prompt->setVisible(!loading);
    if (loading) {
        const QString text = QString("Loading %1…").arg(name);
        if (m_loading->text() != text || m_loading->isHidden()) m_loading->start(text);
        m_loading->setToolTip("First use may download files");
    } else {
        m_loading->stop();
    }
    m_promptError->setText(error);
    m_promptError->setVisible(!error.isEmpty());
    m_loadModel->setText(loadText);
    m_loadModel->setVisible(!loadText.isEmpty());
    m_chatMode->setEnabled(enabled);
    m_toolMode->setEnabled(enabled);
    m_send->setVisible(!loading);
    m_send->setEnabled(enabled);
    m_attach->setEnabled(enabled);
}

QPushButton *HomePanel::makeCard(const QString &key) {
    auto *card = new CardButton(m_continue);
    card->setObjectName("homeCard");
    card->setProperty("card", key);
    card->setCursor(Qt::PointingHandCursor);
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    policy.setHeightForWidth(true);
    card->setSizePolicy(policy);
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(8);
    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    auto *icon = new QLabel(card);
    icon->setObjectName("homeCardIcon");
    icon->setFixedSize(14, 14);
    head->addWidget(icon);
    head->addWidget(label({}, "homeCardKind", card));
    head->addStretch();
    head->addWidget(label({}, "homeCardMeta", card));
    layout->addLayout(head);
    layout->addWidget(new ElideLabel("homeCardTitle", card));
    auto *body = label({}, "homeCardBody", card);
    body->setWordWrap(true);
    layout->addWidget(body);
    layout->addWidget(new LossSparkline(card));
    auto *bar = new ProgressBar(card);
    bar->setObjectName("homeCardProgress");
    bar->setTextVisible(false);
    bar->setRange(0, 100);
    bar->setFixedHeight(5);
    layout->addWidget(bar);
    layout->addWidget(new FooterLabel(card));
    layout->addStretch();
    for (auto *child : card->findChildren<QWidget *>()) child->setAttribute(Qt::WA_TransparentForMouseEvents);
    connect(card, &QPushButton::clicked, this, [this, card] {
        const QString target = card->property("target").toString();
        const QString which = card->property("card").toString();
        if (which == "training") emit openRunRequested(target);
        else if (which == "chat") emit openChatRequested(target);
        else if (which == "download") emit openDownloadsRequested();
        else if (which == "blueprint") emit openBlueprintRunRequested(target);
    });
    return card;
}

void HomePanel::fillCard(QPushButton *card, const Card &content) {
    card->setProperty("target", content.target);
    const QString key = card->property("card").toString();
    const QString iconName = key == "training" ? "activity" : key == "chat" ? "message-circle" : key == "download" ? "download" : "workflow";
    auto *icon = card->findChild<QLabel *>("homeCardIcon");
    if (key == "training" && content.tone == "live") {
        // H5: a green dot marks a run that is training now.
        const qreal dpr = devicePixelRatioF();
        QPixmap dot(QSize(14, 14) * dpr);
        dot.setDevicePixelRatio(dpr);
        dot.fill(Qt::transparent);
        QPainter painter(&dot);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(Theme::statusSuccess()));
        painter.drawEllipse(QRectF(3.5, 3.5, 7, 7));
        painter.end();
        icon->setPixmap(dot);
    } else {
        icon->setPixmap(Theme::coloredIcon(iconName, QColor(content.tone == "live" ? Theme::statusSuccess() : Theme::textSecondary()), 14).pixmap(14, 14));
    }
    auto *kind = card->findChild<QLabel *>("homeCardKind");
    kind->setText(content.kind);
    setTone(kind, content.tone);
    card->findChild<QLabel *>("homeCardMeta")->setText(content.meta);
    static_cast<ElideLabel *>(card->findChild<QLabel *>("homeCardTitle"))->setFullText(content.title);
    auto *body = card->findChild<QLabel *>("homeCardBody");
    body->setText(content.body);
    body->setVisible(!content.body.isEmpty());
    auto *chart = static_cast<LossSparkline *>(card->findChild<QWidget *>("homeLossChart"));
    chart->setHistory(content.history);
    chart->setVisible(chart->count() >= 2);
    auto *bar = card->findChild<ProgressBar *>("homeCardProgress");
    bar->setVisible(content.percent >= 0 && chart->isHidden());
    if (content.percent >= 0) bar->setValue(content.percent);
    auto *footer = static_cast<FooterLabel *>(card->findChild<QLabel *>("homeCardFooter"));
    footer->setParts(content.footer);
    footer->setVisible(!content.footer.isEmpty());
    card->setAccessibleName(QString("Continue: %1, %2").arg(content.kind, content.title));
    card->setToolTip(content.title);
}

void HomePanel::renderContinue() {
    QList<QPair<QString, Card>> wanted;
    QList<AppState::Activity> downloads;
    if (m_state)
        for (const auto &activity : m_state->activities()) {
            if (activity.kind == "download") downloads << activity;
        }
    if (m_state)
        for (const auto &activity : m_state->activities()) {
            if (activity.kind != "training") continue;
            const QString id = activity.id.mid(QString("training:").size());
            Card card{"Training", "live", activity.percent >= 0 ? QString("%1%").arg(activity.percent) : QString(), activity.title, {},
                      activity.percent, activity.detail.isEmpty() ? QString() : activity.detail.left(1).toUpper() + activity.detail.mid(1), id, {}};
            if (m_job.value("id").toString() == id) {
                // Training's own reading of the job: loss curve, loss, step and LoRA rank.
                QStringList footer;
                if (m_job.value("loss").isDouble()) footer << "Loss " + mono(QString::number(m_job.value("loss").toDouble(), 'f', 2));
                if (m_job.value("total_steps").toInt() > 0)
                    footer << "Step " + mono(QString("%1/%2").arg(m_job.value("current_step").toInt()).arg(m_job.value("total_steps").toInt()));
                const QJsonValue rank = m_job.value("config").toObject().value("rank");
                if (rank.isDouble()) footer << QString("LoRA r%1").arg(rank.toInt());
                if (!footer.isEmpty()) card.footer = footer.join(" · ");
                // H5: the time left, estimated from the steps done so far; the percent until there is one.
                const QString left = timeLeft(m_job);
                if (!left.isEmpty()) card.meta = left;
                card.history = m_job.value("history").toArray();
            }
            wanted.append({"training", card});
            break;
        }
    if (m_store && !m_store->list().isEmpty()) {
        const ChatSummary chat = m_store->list().first();
        // The preview needs the chat file: read it only when that chat changed, not on every progress tick.
        const QString key = chat.id + '@' + QString::number(chat.updated.toMSecsSinceEpoch());
        if (key != m_chatKey) {
            m_chatKey = key;
            m_chatPreview.clear();
            m_chatMessages = 0;
            if (const auto tree = m_store->load(chat.id)) {
                const auto path = tree->activePath();
                m_chatMessages = path.size();
                for (auto it = path.crbegin(); it != path.crend(); ++it)
                    if (tree->role(*it) == "assistant") { m_chatPreview = tree->content(*it).simplified(); break; }
                m_chatKnowledge = tree->knowledge().value("enabled").toBool();
            }
            if (m_chatPreview.size() > 140) m_chatPreview = m_chatPreview.left(139).trimmed() + QChar(0x2026);
        }
        wanted.append({"chat", Card{"Conversation", {}, ageText(chat.updated), chat.title.isEmpty() ? QString("New chat") : chat.title,
                                    m_chatPreview, -1,
                                    // H6: the messages and whether Knowledge is on (chat files do not record the model).
                                    QStringList{m_chatMessages ? countOf(m_chatMessages, "message") : QString(),
                                                m_chatKnowledge ? QString("Knowledge on") : QString()}.filter(QRegularExpression(".")).join(" · "),
                                    chat.id, {}}});
    }
    if (!downloads.isEmpty()) {
        const auto &download = downloads.first();
        QStringList footer;
        QString meta = download.percent >= 0 ? QString("%1%").arg(download.percent) : QString();
        if (m_download.value("id").toString() == download.id) {
            const double done = m_download.value("bytes_done").toDouble(), total = m_download.value("bytes_total").toDouble();
            const double rate = m_download.value("bytes_per_second").toDouble();
            if (total > 0) footer << mono(downloadPair(done, total));
            const QString variant = variantOf(m_download.value("file").toString());
            if (!variant.isEmpty()) footer << variant;
            const QString left = minutesLeft(m_download.value("eta_seconds").toDouble(-1));
            if (!left.isEmpty()) footer << left;
            if (rate > 0) meta = formatBytes(qint64(rate)) + "/s";
        }
        if (footer.isEmpty() && !download.detail.isEmpty()) footer << download.detail;
        if (downloads.size() > 1) footer << countOf(downloads.size() - 1, "more queued", "more queued");
        wanted.append({"download", Card{"Downloading", {}, meta, download.title, {}, download.percent, footer.join(" · "), download.id, {}}});
    }
    if (!m_lastRun.isEmpty() && !m_lastRun.value("id").toString().isEmpty()) {
        const QString status = m_lastRun.value("status").toString();
        const auto created = m_lastRun.value("created").toVariant().toLongLong();
        wanted.append({"blueprint", Card{"Blueprint run", status == "running" ? "live" : QString(),
                                         created > 0 ? ageText(QDateTime::fromMSecsSinceEpoch(created)) : QString(),
                                         m_lastRun.value("name").toString("Blueprint run"), {}, -1,
                                         QStringList{m_lastRun.value("project").toString(), BlueprintPreview::statusLabel(status)}
                                             .filter(QRegularExpression(".")).join(" · "),
                                         m_lastRun.value("id").toString(), {}}});
    }

    QStringList keys;
    for (const auto &[key, content] : wanted) keys << key;
    // Cards that no longer apply go; the rest are updated in place so focus and hover survive progress ticks.
    for (auto it = m_cardWidgets.begin(); it != m_cardWidgets.end();) {
        if (!keys.contains(it.key())) { delete it.value(); it = m_cardWidgets.erase(it); }
        else ++it;
    }
    for (auto *card : std::as_const(m_cardWidgets)) m_continueGrid->removeWidget(card);
    // H3: a fixed three-column grid; one or two cards keep a column's width each.
    for (int i = 0; i < kCardColumns; ++i) m_continueGrid->setColumnStretch(i, 1);
    for (int i = 0; i < wanted.size(); ++i) {
        const auto &[key, content] = wanted[i];
        QPushButton *&card = m_cardWidgets[key];
        if (!card) card = makeCard(key);
        fillCard(card, content);
        m_continueGrid->addWidget(card, i / kCardColumns, i % kCardColumns);
    }
    // Empty cells hold a zero-height filler, so the columns stay equal (an empty grid column would collapse).
    while (m_fillers.size() < kCardColumns) {
        auto *filler = new QWidget(m_continue);
        filler->setObjectName("homeContinueFiller");
        filler->setFixedHeight(0);
        m_fillers.append(filler);
    }
    for (int i = 0; i < kCardColumns; ++i) {
        m_continueGrid->removeWidget(m_fillers[i]);
        const bool used = i < wanted.size();
        m_fillers[i]->setVisible(!used);
        if (!used) m_continueGrid->addWidget(m_fillers[i], 0, i);
    }
    const bool changed = keys != m_cards;
    m_cards = keys;
    m_continue->setVisible(!m_cards.isEmpty());
    if (changed) scheduleRowFit();
}

void HomePanel::renderMachine() {
    const bool hasStats = !m_stats.isEmpty();
    const double used = m_telemetry.value("used_bytes").toDouble(-1), total = m_telemetry.value("total_bytes").toDouble(-1);
    const bool hasMemory = used >= 0 && total > 0;
    const double models = m_storage.value("models").toObject().value("bytes").toDouble(-1);
    const double free = m_storage.value("free_bytes").toDouble(-1), disk = m_storage.value("disk_total_bytes").toDouble(-1);
    const bool hasStorage = models >= 0 && free >= 0;
    const QString folder = m_storage.value("data_directory").toString();

    m_tiles->setVisible(hasStats);
    if (hasStats) {
        const auto count = [this](const char *section, const char *key) {
            const QJsonValue value = m_stats.value(QLatin1String(section)).toObject().value(QLatin1String(key));
            return value.isDouble() ? QLocale().toString(value.toInteger()) : QString("–");
        };
        m_machineValues[0]->setText(count("models", "total"));
        m_machineValues[1]->setText(count("adapters", "total"));
        m_machineValues[2]->setText(count("knowledge", "documents"));
    }
    m_vramRow->setVisible(hasMemory);
    if (hasMemory) {
        const QString kind = m_telemetry.value("kind").toString();
        m_vramRow->findChild<QLabel *>("homeMeterCaption")->setText(kind.isEmpty() ? QString("Memory") : kind);
        m_vramText->setText(memoryUse(used, total));
        m_vramBar->setValue(qBound(0, qRound(used * 100 / total), 100));
    }
    m_storageRow->setVisible(hasStorage);
    if (hasStorage) {
        m_storageText->setText(QString("%1 · %2 free").arg(formatBytes(qint64(models)), formatBytes(qint64(free))));
        // A share of the disk only when the model cache is on the disk that was measured.
        const bool sameDisk = m_storage.value("cache_on_data_volume").toBool(true);
        m_storageBar->setValue(disk > 0 && sameDisk ? qBound(0, qRound(models * 100 / disk), 100) : 0);
        m_storageBar->setVisible(disk > 0 && sameDisk);
    }
    m_folderRow->setVisible(!folder.isEmpty());
    static_cast<ElideLabel *>(m_folderText)->setFullText(shortPath(folder));
    m_folderText->setToolTip(QDir::toNativeSeparators(folder));
    const QString device = m_telemetry.value("device").toString();
    const QString accelerator = m_telemetry.value("accelerator").toString();
    const QString badge = accelerator == "CUDA" ? accelerator : shortDeviceName(device);
    UiKit::setBadge(m_device, badge, "muted");
    m_device->setToolTip(device);
    m_device->setVisible(!badge.isEmpty());
    m_machine->setVisible(hasStats || hasMemory || hasStorage || !folder.isEmpty());
}

QList<HomePanel::Row> HomePanel::activityRows() const {
    QList<Row> rows;
    if (m_store)
        for (const auto &chat : m_store->list().mid(0, kActivityKept))
            rows.append({"chat", chat.title.isEmpty() ? QString("New chat") : chat.title, "Chat", QString(QChar(0x2014)), {}, chat.id,
                         chat.updated});
    for (const auto &value : m_jobs) {
        const auto job = value.toObject();
        QDateTime when = QDateTime::fromString(job["created_at"].toString(), Qt::ISODateWithMs);
        if (!when.isValid()) when = QDateTime::fromString(job["created_at"].toString(), Qt::ISODate);
        rows.append({"run", job["name"].toString("Training run"), "Training run", shortModel(job["base_model"].toString()),
                     toneOf(job["status"].toString()), job["id"].toString(), when.toLocalTime()});
    }
    for (const auto &value : m_runs) {
        const auto run = value.toObject();
        const auto created = run["created"].toVariant().toLongLong();
        rows.append({"blueprint", run["name"].toString("Blueprint run"), "Blueprint run", QString(QChar(0x2014)),
                     toneOf(run["status"].toString()), run["id"].toString(),
                     created > 0 ? QDateTime::fromMSecsSinceEpoch(created) : QDateTime()});
    }
    for (const auto &entry : m_activity)
        rows.append({"model", entry.name, entry.action, QString(QChar(0x2014)), toneOf(entry.status), entry.name, entry.time});
    std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.time > b.time; });
    // H9: rows that read the same (kind, name, model and outcome) are one row, the newest.
    QSet<QString> seen;
    QList<Row> unique;
    for (const auto &row : std::as_const(rows))
        if (!seen.contains(row.category + '\n' + row.name + '\n' + row.kind + '\n' + row.model + '\n' + row.tone)) {
            seen.insert(row.category + '\n' + row.name + '\n' + row.kind + '\n' + row.model + '\n' + row.tone);
            unique.append(row);
        }
    return unique;
}

void HomePanel::renderActivity() {
    QList<Row> rows;
    for (const auto &row : activityRows()) {
        const bool wanted = m_filter == "all" || row.category == m_filter || (m_filter == "run" && row.category == "blueprint");
        if (wanted) rows.append(row);
    }
    const bool any = !activityRows().isEmpty();
    rows = rows.mid(0, m_rowLimit);
    QStringList identity;
    for (const auto &row : std::as_const(rows))
        identity << row.category + '|' + row.target + '|' + row.name + '|' + row.kind + '|' + row.tone + '|' + ageText(row.time);
    m_activitySection->setVisible(any);
    // Alone, this machine spans the column; beside the activity list it keeps a fixed width.
    m_machine->setMinimumWidth(any && !m_stacked ? kMachineWidth : 0);
    m_machine->setMaximumWidth(any && !m_stacked ? kMachineWidth : QWIDGETSIZE_MAX);
    if (identity == m_shownRows && m_activityRows->count() == rows.size()) return;
    m_shownRows = identity;
    while (auto *item = m_activityRows->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    for (const auto &entry : std::as_const(rows)) {
        auto *row = new QPushButton(m_activitySection);
        row->setObjectName("homeActivityRow");
        row->setProperty("kind", entry.category);
        row->setCursor(Qt::PointingHandCursor);
        row->setFixedHeight(kRowHeight);
        row->setAccessibleName(QString("%1, %2, %3").arg(entry.name, entry.kind, ageText(entry.time)));
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(14, 0, 14, 0);
        layout->setSpacing(12);
        auto *dot = new QLabel(row);
        dot->setObjectName("homeActivityDot");
        dot->setFixedSize(8, 8);
        // H8: the dot names the kind: a live run green, a finished run blue, a download orange, a blueprint purple,
        // a chat grey; a failure stays red.
        const QString kindTone = entry.tone == "error" ? QStringLiteral("error")
                               : entry.category == "run" ? (entry.tone == "live" ? QStringLiteral("training") : QStringLiteral("finished"))
                               : entry.category == "blueprint" ? QStringLiteral("blueprint")
                               : entry.category == "model" && entry.kind.contains("Download", Qt::CaseInsensitive) ? QStringLiteral("download")
                               : QString();
        dot->setProperty("tone", kindTone);
        layout->addWidget(dot);
        auto *name = new ElideLabel("homeActivityName", row);
        name->setFullText(entry.name);
        layout->addWidget(name, 1);
        auto *kind = new ElideLabel("homeActivityMeta", row);
        kind->setFullText(entry.kind);
        kind->setFixedWidth(110);
        kind->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);   // an Ignored width would hint 0 and be squeezed
        layout->addWidget(kind);
        auto *model = new ElideLabel("homeActivityMeta", row);
        model->setFullText(entry.model);
        model->setFixedWidth(130);
        model->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);   // an Ignored width would hint 0 and be squeezed
        layout->addWidget(model);
        auto *when = label(ageText(entry.time), "homeActivityWhen", row);
        when->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        when->setFixedWidth(80);
        layout->addWidget(when);
        for (auto *child : row->findChildren<QWidget *>()) child->setAttribute(Qt::WA_TransparentForMouseEvents);
        connect(row, &QPushButton::clicked, this, [this, category = entry.category, target = entry.target] {
            if (category == "chat") emit openChatRequested(target);
            else if (category == "run") emit openRunRequested(target);
            else if (category == "blueprint") emit openBlueprintRunRequested(target);
            else emit openDownloadsRequested();
        });
        m_activityRows->addWidget(row);
    }
}
