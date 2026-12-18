#include "widgets/modelchip.h"
#include "appstate.h"
#include "theme.h"
#include "widgets/busydots.h"

#include <QEvent>
#include <QMenu>
#include <QPainter>
#include <QPixmap>

namespace {
constexpr int kIcon = 14;
constexpr int kMaxWidth = 340;
}

ModelChip::ModelChip(AppState *state, QWidget *parent)
    : Button(parent), m_state(state), m_dots(new BusyDots(kIcon, this)) {
    setObjectName("modelChip");
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setFixedHeight(32);
    setMaximumWidth(kMaxWidth);
    setProperty("leftAligned", true);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setIconSize(QSize(kIcon, kIcon));
    m_dots->setRunning(false);
    connect(m_state, &AppState::changed, this, &ModelChip::sync);
    connect(this, &QPushButton::clicked, this, [this] {
        if (QMenu *menu = menuForState()) menu->popup(mapToGlobal(QPoint(0, height() + 4)));
        else if (m_state->model() != AppState::Model::Loading) emit pickRequested();
    });
    sync();
}

QMenu *ModelChip::menuForState() {
    const auto model = m_state->model();
    if (model != AppState::Model::Loaded && model != AppState::Model::Generating) return nullptr;
    if (!m_menu) {
        m_menu = new QMenu(this);
        m_menu->setObjectName("modelChipMenu");
        m_menu->addAction(tr("Switch model…"), this, &ModelChip::pickRequested);
        m_menu->addAction(tr("Adapter…"), this, &ModelChip::adapterRequested);
        auto *engines = m_menu->addMenu(tr("Engine"));
        const QList<QPair<QString, QString>> choices{{tr("Automatic"), ""}, {"vLLM", "vllm"}, {"llama.cpp", "llamacpp"},
                                                     {"torch", "torch"}, {"Ollama", "ollama"}};
        for (const auto &[label, id] : choices)
            engines->addAction(label, this, [this, id] { emit engineRequested(id); });
        m_menu->addSeparator();
        m_menu->addAction(tr("Unload"), this, &ModelChip::unloadRequested);
    }
    // Nothing changes the model while a reply is being written.
    const bool idle = model == AppState::Model::Loaded;
    for (auto *action : m_menu->actions()) action->setEnabled(idle);
    return m_menu;
}

void ModelChip::sync() {
    const auto model = m_state->model();
    const auto loaded = m_state->loadedModel();
    QString tip;
    switch (model) {
    case AppState::Model::None:
        m_display = tr("No model loaded");
        tip = tr("Choose a model to load");
        break;
    case AppState::Model::Loading:
        m_display = tr("Loading %1…").arg(loaded.name);
        tip = m_display;
        break;
    case AppState::Model::Loaded:
    case AppState::Model::Generating:
        m_display = loaded.name + " · " + loaded.engine + (loaded.adapter.isEmpty() ? QString() : " · " + loaded.adapter);
        tip = m_display + (model == AppState::Model::Generating ? tr("\nResponding…") : QString());
        break;
    case AppState::Model::Failed:
        m_display = tr("Load failed");
        tip = tr("%1 could not be loaded: %2").arg(loaded.name, m_state->modelError());
        break;
    }
    setProperty("modelState", int(model));
    setProperty("generating", model == AppState::Model::Generating);
    setToolTip(tip);
    setAccessibleName(tr("Model: %1").arg(m_display));
    m_dots->setRunning(model == AppState::Model::Loading);
    setIcon(dotIcon());
    applyText();
}

QIcon ModelChip::dotIcon() const {
    // A status dot (the busy dots sit on top of an empty icon while loading).
    const qreal dpr = devicePixelRatioF();
    QPixmap pixmap(QSize(kIcon, kIcon) * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    const auto model = m_state->model();
    if (model != AppState::Model::Loading) {
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        const QString colour = model == AppState::Model::Failed ? Theme::statusError()
                               : model == AppState::Model::None ? Theme::textMuted()
                                                                : Theme::statusSuccess();
        painter.setBrush(QColor(colour));
        const qreal radius = model == AppState::Model::Generating ? 4.0 : 3.5;
        painter.drawEllipse(QPointF(kIcon / 2.0, kIcon / 2.0), radius, radius);
        if (model == AppState::Model::Generating) {   // a ring marks a reply in progress
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(QColor(colour), 1.2));
            painter.drawEllipse(QPointF(kIcon / 2.0, kIcon / 2.0), 6.2, 6.2);
        }
    }
    return QIcon(pixmap);
}

void ModelChip::applyText() {
    // Elide to what fits the chip's widest size; sizeHint then never asks for more.
    setText(QString());
    const int overhead = Button::sizeHint().width();
    const int room = qMax(40, kMaxWidth - overhead - 2);
    setText(fontMetrics().elidedText(m_display, Qt::ElideMiddle, room));
    updateGeometry();
    // The busy dots take the icon's place at the left of the label.
    const QRect label = labelRect();
    const int x = label.isValid() ? label.left() : 10;
    m_dots->move(x, (height() - kIcon) / 2);
}

void ModelChip::resizeEvent(QResizeEvent *event) {
    Button::resizeEvent(event);
    const QRect label = labelRect();
    m_dots->move(label.isValid() ? label.left() : 10, (height() - kIcon) / 2);
}

void ModelChip::changeEvent(QEvent *event) {
    Button::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange) {
        setIcon(dotIcon());
        applyText();
    }
}
