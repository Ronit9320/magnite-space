#include "widgets/modelpicker.h"

#include "theme.h"

#include <QApplication>
#include <QDateTime>
#include <QFrame>
#include <QKeyEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QVBoxLayout>

namespace {
constexpr int kTypedRole = Qt::UserRole + 1;   // the row loads the typed text as a model ID
constexpr int kMaxRows = 8;
constexpr int kGap = 6;                         // between the button and the list
constexpr int kChevron = 14;
qint64 g_lastHide = 0;                          // a click that closed the list must not reopen it
}

ModelPicker::ModelPicker(QWidget *parent) : Button(parent) {
    setObjectName("conversationModelPicker");
    setAccessibleName("Model");
    setCursor(Qt::PointingHandCursor);
    setAutoDefault(false);
    setProperty("quietFocus", true);
    setMaximumWidth(260);
    setDisplay("Choose a model", true);
    connect(this, &QPushButton::clicked, this, [this] {
        if (isPopupVisible()) { hidePopup(); return; }
        if (QDateTime::currentMSecsSinceEpoch() - g_lastHide < 250) return;
        showPopup();
    });
}

void ModelPicker::setModels(const QList<QPair<QString, QString>> &models) {
    m_models = models;
    if (isPopupVisible()) fillList();
}

const QList<QPair<QString, QString>> &ModelPicker::engines() {
    static const QList<QPair<QString, QString>> list{{tr("Automatic"), ""}, {"vLLM", "vllm"}, {"llama.cpp", "llamacpp"},
                                                     {"PyTorch", "torch"}, {"Ollama", "ollama"}};
    return list;
}

QString ModelPicker::engineLabel(const QString &id) {
    for (const auto &[label, value] : engines()) if (value == id) return label;
    return id;
}

void ModelPicker::setEngine(const QString &id) {
    m_engine = id;
    if (!m_engineRow) return;
    m_engineRow->setText(tr("Engine: %1").arg(engineLabel(id)));
    m_engineRow->setAccessibleName(m_engineRow->text());
}

int ModelPicker::findId(const QString &id) const {
    if (id.isEmpty()) return -1;
    for (int row = 0; row < m_models.size(); ++row)
        if (m_models[row].second == id) return row;
    return -1;
}

void ModelPicker::setDisplay(const QString &text, bool accent) {
    m_display = text;
    m_accent = accent;
    setText(text);
    setProperty("primary", accent);
    setFlat(!accent);
    setToolTip(accent ? "Choose a model to load" : m_loaded.isEmpty() ? text : m_loaded);
    update();
}

void ModelPicker::changeEvent(QEvent *event) {
    Button::changeEvent(event);
    if (event->type() == QEvent::StyleChange || event->type() == QEvent::PaletteChange) update();
}

// The label is the button's own; the chevron is drawn in the right padding the stylesheet reserves,
// pointing up while the list (which opens upward) is showing.
void ModelPicker::paintEvent(QPaintEvent *event) {
    Button::paintEvent(event);
    QPainter painter(this);
    const QColor tone(!isEnabled() ? Theme::textMuted() : m_accent ? Theme::accentText() : Theme::textSecondary());
    const QString name = isPopupVisible() ? "chevron-up" : "chevron-down";
    const QRect box(width() - 10 - kChevron, (height() - kChevron) / 2, kChevron, kChevron);
    Theme::coloredIcon(name, tone, kChevron).paint(&painter, box);
}

void ModelPicker::buildPopup() {
    m_popup = new QWidget(this, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    m_popup->setObjectName("modelPickerWindow");
    m_popup->setAttribute(Qt::WA_TranslucentBackground);
    m_popup->installEventFilter(this);
    auto *outer = new QVBoxLayout(m_popup);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *frame = new QFrame(m_popup);
    frame->setObjectName("modelPickerPopup");
    outer->addWidget(frame);
    auto *layout = new QVBoxLayout(frame);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(4);
    m_filter = new QLineEdit(frame);
    m_filter->setObjectName("modelPickerFilter");
    m_filter->setPlaceholderText("Filter models or type an ID");
    m_filter->setAccessibleName("Filter models");
    m_filter->installEventFilter(this);
    layout->addWidget(m_filter);
    m_list = new QListWidget(frame);
    m_list->setObjectName("modelPickerList");
    m_list->setAccessibleName("Models");
    m_list->setFocusPolicy(Qt::NoFocus);   // typing stays in the filter; the arrows move the list from there
    m_list->setMouseTracking(true);
    m_list->setUniformItemSizes(true);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setIconSize(QSize(14, 14));
    layout->addWidget(m_list);
    // The engine for the next load, in reach before any model is loaded.
    auto *engineRule = new QFrame(frame);
    engineRule->setObjectName("modelPickerRule");
    engineRule->setFixedHeight(1);
    layout->addWidget(engineRule);
    m_engineRow = new Button(frame);
    m_engineRow->setObjectName("modelPickerEngine");
    m_engineRow->setFlat(true);
    m_engineRow->setProperty("leftAligned", true);
    m_engineRow->setProperty("quietFocus", true);
    m_engineRow->setFocusPolicy(Qt::NoFocus);
    m_engineRow->setToolTip(tr("What runs the model you choose. Automatic picks the engine that fits its files."));
    auto *engineLine = new QHBoxLayout(m_engineRow);
    engineLine->setContentsMargins(0, 0, 8, 0);
    engineLine->addStretch(1);
    auto *chevron = new QLabel(m_engineRow);
    chevron->setFixedSize(12, 12);
    chevron->setAttribute(Qt::WA_TransparentForMouseEvents);
    chevron->setProperty("themeIcon", "chevron-right");
    chevron->setProperty("themeIconSize", 12);
    chevron->setPixmap(Theme::coloredIcon("chevron-right", QColor(Theme::textMuted()), 12).pixmap(12, 12));
    engineLine->addWidget(chevron);
    layout->addWidget(m_engineRow);
    connect(m_engineRow, &QPushButton::clicked, this, [this] {
        auto *menu = new QMenu(m_engineRow);
        menu->setObjectName("modelPickerEngines");
        menu->setAttribute(Qt::WA_DeleteOnClose);
        for (const auto &[label, id] : engines()) {
            auto *action = menu->addAction(label, this, [this, id = id] { setEngine(id); emit engineChosen(id); });
            action->setCheckable(true);
            action->setChecked(id == m_engine);
        }
        m_engineRow->setDown(true);   // the row stays lit while its list is open, like a menu's own submenu row
        connect(menu, &QMenu::aboutToHide, m_engineRow, [this] { m_engineRow->setDown(false); });
        menu->popup(enginesPosition(menu));
    });
    setEngine(m_engine);
    m_unloadRule = new QFrame(frame);
    m_unloadRule->setObjectName("modelPickerRule");
    m_unloadRule->setFixedHeight(1);
    layout->addWidget(m_unloadRule);
    m_unload = new Button("Unload model", frame);
    m_unload->setObjectName("modelPickerUnload");
    m_unload->setFlat(true);
    m_unload->setProperty("leftAligned", true);
    m_unload->setProperty("quietFocus", true);
    m_unload->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(m_unload);
    connect(m_filter, &QLineEdit::textChanged, this, &ModelPicker::fillList);
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        m_list->setCurrentItem(item);
        choose();
    });
    connect(m_list, &QListWidget::itemEntered, this, [this](QListWidgetItem *item) { m_list->setCurrentItem(item); });
    connect(m_unload, &QPushButton::clicked, this, [this] {
        hidePopup();
        emit unloadRequested();
    });
}

// Beside the list, its first engine level with the row that opened it. Near the bottom of the window it grows
// upwards from the list's own bottom edge instead, and without room on the right it opens on the left.
// The two always touch: a Wayland compositor closes a popup that does not touch its parent as soon as it opens.
QPoint ModelPicker::enginesPosition(QMenu *menu) const {
    menu->ensurePolished();
    const QSize size = menu->sizeHint();
    const QRect first = menu->actionGeometry(menu->actions().first());
    const QRect list(m_popup->mapToGlobal(QPoint(0, 0)), m_popup->size());
    const QRect row(m_engineRow->mapToGlobal(QPoint(0, 0)), m_engineRow->size());
    const QRect room(window()->mapToGlobal(QPoint(0, 0)), window()->size());
    int x = list.right() + 1;
    if (x + size.width() > room.right() && list.left() - size.width() >= room.left()) x = list.left() - size.width();
    int y = row.center().y() - first.center().y();
    if (y + size.height() > room.bottom()) y = list.bottom() + 1 - size.height();
    return {x, y};
}

void ModelPicker::fillList() {
    const QString query = m_filter->text().trimmed();
    const QString current = m_list->currentItem() ? m_list->currentItem()->data(Qt::UserRole).toString() : QString();
    m_list->clear();
    QPixmap blank(14, 14);
    blank.fill(Qt::transparent);
    const QIcon none(blank), check = Theme::coloredIcon("check", QColor(Theme::accentPrimary()), 14);
    for (const auto &model : m_models) {
        if (!query.isEmpty() && !model.first.contains(query, Qt::CaseInsensitive) && !model.second.contains(query, Qt::CaseInsensitive))
            continue;
        auto *item = new QListWidgetItem(model.second == m_loaded ? check : none, model.first, m_list);
        item->setData(Qt::UserRole, model.second);
        item->setToolTip(model.second);
        item->setData(Qt::AccessibleDescriptionRole, model.second == m_loaded ? QString("Loaded") : QString());
    }
    if (!query.isEmpty() && m_list->count() == 0) {
        // Nothing listed matches: the text may be a model ID (a Hub repository or a file path).
        auto *item = new QListWidgetItem(none, QString("Load “%1”").arg(query), m_list);
        item->setData(Qt::UserRole, query);
        item->setData(kTypedRole, true);
        item->setToolTip("Load this model ID");
    }
    int row = -1;
    const QString prefer = !current.isEmpty() ? current : !m_loaded.isEmpty() ? m_loaded : m_selected;
    for (int i = 0; i < m_list->count() && row < 0; ++i)
        if (m_list->item(i)->data(Qt::UserRole).toString() == prefer) row = i;
    if (row < 0 && m_list->count() > 0) row = 0;
    m_list->setCurrentRow(row);
    const bool loaded = !m_loaded.isEmpty();
    m_unloadRule->setVisible(loaded);
    m_unload->setVisible(loaded);
    if (m_popup->isVisible()) place();
}

void ModelPicker::place() {
    // Measure with the stylesheet applied (row padding), or the list opens too short and drifts down.
    m_popup->ensurePolished();
    for (auto *child : m_popup->findChildren<QWidget *>()) child->ensurePolished();
    const int rows = qBound(1, m_list->count(), kMaxRows);
    const int rowHeight = m_list->count() ? qMax(m_list->sizeHintForRow(0), 28) : 28;
    m_list->setFixedHeight(rows * rowHeight + 2 * m_list->frameWidth() + 4);
    int widest = 0;
    for (int i = 0; i < m_list->count(); ++i) widest = qMax(widest, m_list->fontMetrics().horizontalAdvance(m_list->item(i)->text()));
    const int width = qBound(qMax(260, this->width()), widest + 72, 380);
    m_popup->setFixedWidth(width);
    if (m_popup->layout()) m_popup->layout()->activate();
    m_popup->adjustSize();
    const QSize size = m_popup->sizeHint().expandedTo(QSize(width, 0));
    // Right edge in line with the button, opening upward over the conversation; below if there is no room.
    // Without a visible button of its own (Chat with a model loaded), it drops down from the anchor instead.
    if (!isVisible() && m_anchor && m_anchor->isVisible()) {
        const QScreen *screen = m_anchor->screen();
        const QRect bounds = screen ? screen->availableGeometry() : QRect();
        QPoint at = m_anchor->mapToGlobal(QPoint(m_anchor->width() - size.width(), m_anchor->height() + kGap));
        if (bounds.isValid()) at.setX(qBound(bounds.left(), at.x(), qMax(bounds.left(), bounds.right() - size.width())));
        m_popup->resize(size);
        m_popup->move(at);
        return;
    }
    QPoint at = mapToGlobal(QPoint(this->width() - size.width(), -size.height() - kGap));
    const QScreen *screen = this->screen();
    const QRect bounds = screen ? screen->availableGeometry() : QRect(at, size);
    if (at.y() < bounds.top()) at.setY(mapToGlobal(QPoint(0, height() + kGap)).y());
    at.setX(qBound(bounds.left(), at.x(), qMax(bounds.left(), bounds.right() - size.width())));
    m_popup->resize(size);
    m_popup->move(at);
}

void ModelPicker::showPopup() {
    if (!isEnabled()) return;
    if (!m_popup) buildPopup();
    m_filter->clear();
    m_list->setCurrentRow(-1);
    fillList();
    place();
    m_popup->show();
    place();   // once more with the shown size, so the list's bottom edge sits just above the button
    m_popup->raise();
    m_popup->activateWindow();
    m_filter->setFocus(Qt::PopupFocusReason);
    update();
}

void ModelPicker::hidePopup() {
    if (m_popup && m_popup->isVisible()) m_popup->hide();
}

bool ModelPicker::isPopupVisible() const { return m_popup && m_popup->isVisible(); }

void ModelPicker::choose() {
    auto *item = m_list->currentItem();
    if (!item) return;
    const QString id = item->data(Qt::UserRole).toString().trimmed();
    hidePopup();
    if (id.isEmpty()) return;
    m_selected = id;
    emit chosen(id);
}

bool ModelPicker::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_popup && event->type() == QEvent::Hide) {
        g_lastHide = QDateTime::currentMSecsSinceEpoch();
        update();
    }
    if ((watched == m_filter || watched == m_popup) && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        switch (key->key()) {
        case Qt::Key_Down:
        case Qt::Key_Up: {
            if (!m_list->count()) return true;
            const int step = key->key() == Qt::Key_Down ? 1 : -1;
            m_list->setCurrentRow(qBound(0, m_list->currentRow() + step, m_list->count() - 1));
            return true;
        }
        case Qt::Key_Return:
        case Qt::Key_Enter:
            choose();
            return true;
        case Qt::Key_Escape:
            hidePopup();
            return true;
        default:
            break;
        }
    }
    return Button::eventFilter(watched, event);
}
