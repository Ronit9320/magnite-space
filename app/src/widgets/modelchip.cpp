#include "widgets/modelchip.h"
#include "appstate.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/busydots.h"
#include "widgets/modelpicker.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QStyle>
#include <QMenu>
#include <QPainter>
#include <QPixmap>

namespace {
constexpr int kIcon = 14;
constexpr int kMaxWidth = 340;
}

ModelChip::ModelChip(AppState *state, QWidget *parent)
    : Button(parent), m_state(state), m_dots(new BusyDots(kIcon, this)), m_dot(new QLabel(this)),
      m_name(new QLabel(this)), m_engine(new QLabel(this)), m_chevron(new QLabel(this)) {
    setObjectName("modelChip");
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setFixedHeight(32);
    setMaximumWidth(kMaxWidth);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_dot->setObjectName("modelChipDot");
    m_name->setObjectName("modelChipName");
    m_engine->setObjectName("modelChipEngine");
    m_chevron->setObjectName("modelChipChevron");
    m_dot->setFixedSize(kIcon, kIcon);
    m_chevron->setFixedSize(kIcon, kIcon);
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(10, 0, 8, 0);
    row->setSpacing(6);
    row->addWidget(m_dots);
    row->addWidget(m_dot);
    row->addWidget(m_name);
    row->addSpacing(2);
    row->addWidget(m_engine);
    row->addStretch(1);
    row->addWidget(m_chevron);
    for (QWidget *part : {static_cast<QWidget *>(m_dots), static_cast<QWidget *>(m_dot), static_cast<QWidget *>(m_name),
                          static_cast<QWidget *>(m_engine), static_cast<QWidget *>(m_chevron)})
        part->setAttribute(Qt::WA_TransparentForMouseEvents);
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
        m_engines = m_menu->addMenu(tr("Engine"));
        for (const auto &[label, id] : ModelPicker::engines()) {
            auto *action = m_engines->addAction(label, this, [this, id = id] { emit engineRequested(id); setEngine(m_chosenEngine); });
            action->setCheckable(true);
            action->setData(id);
        }
        setEngine(m_chosenEngine);
        m_menu->addSeparator();
        m_menu->addAction(tr("Unload"), this, &ModelChip::unloadRequested);
    }
    // Nothing changes the model while a reply is being written.
    const bool idle = model == AppState::Model::Loaded;
    for (auto *action : m_menu->actions()) action->setEnabled(idle);
    return m_menu;
}

void ModelChip::setEngine(const QString &engine) {
    m_chosenEngine = engine;
    if (m_engines) for (auto *action : m_engines->actions()) action->setChecked(action->data().toString() == engine);
}

void ModelChip::sync() {
    const auto model = m_state->model();
    const auto loaded = m_state->loadedModel();
    QString tip;
    m_engineText.clear();
    switch (model) {
    case AppState::Model::None:
        m_display = tr("No model loaded");
        m_nameText = m_display;
        tip = tr("Choose a model to load");
        break;
    case AppState::Model::Loading:
        m_display = tr("Loading %1…").arg(loaded.name);
        m_nameText = m_display;
        tip = m_display;
        break;
    case AppState::Model::Loaded:
    case AppState::Model::Generating:
        m_display = loaded.name + " · " + loaded.engine + (loaded.adapter.isEmpty() ? QString() : " · " + loaded.adapter);
        m_nameText = loaded.name;
        // AS1: while a reply is written the chip reads "responding" with an orange dash in place of the engine.
        m_engineText = model == AppState::Model::Generating ? tr("responding")
                                                            : loaded.engine + (loaded.adapter.isEmpty() ? QString() : " · " + loaded.adapter);
        tip = m_display + (loaded.memoryBytes > 0 ? " · " + formatBytes(loaded.memoryBytes) : QString()) +
              (model == AppState::Model::Generating ? tr("\nResponding…") : QString());
        break;
    case AppState::Model::Failed:
        m_display = tr("Load failed");
        m_nameText = m_display;
        tip = tr("%1 could not be loaded: %2").arg(loaded.name, m_state->modelError());
        break;
    }
    setProperty("modelState", int(model));
    setProperty("generating", model == AppState::Model::Generating);
    setToolTip(tip);
    setAccessibleName(tr("Model: %1").arg(m_display));
    m_dots->setRunning(model == AppState::Model::Loading);
    m_dot->setVisible(model != AppState::Model::Loading);
    m_dot->setPixmap(dotPixmap());
    // The chevron says a click opens something (the menu, or the picker); not while a load runs.
    m_chevron->setVisible(model != AppState::Model::Loading);
    m_chevron->setPixmap(Theme::coloredIcon("chevron-down", QColor(Theme::textMuted()), kIcon).pixmap(kIcon, kIcon));
    style()->unpolish(this);
    style()->polish(this);
    for (QLabel *label : {m_name, m_engine}) { style()->unpolish(label); style()->polish(label); }
    applyText();
}

QPixmap ModelChip::dotPixmap() const {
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
        painter.drawEllipse(QPointF(kIcon / 2.0, kIcon / 2.0), 3.5, 3.5);
    }
    return pixmap;
}

void ModelChip::applyText() {
    // Elide to what fits the chip's widest size: the engine keeps up to a third, the name gets the rest.
    const QMargins margins = layout()->contentsMargins();
    const int fixed = margins.left() + margins.right() + kIcon * 2 + layout()->spacing() * 4 + 2;
    const int room = kMaxWidth - fixed;
    QString engine = m_engine->fontMetrics().elidedText(m_engineText, Qt::ElideRight, room / 3);
    const int engineWidth = engine.isEmpty() ? 0 : m_engine->fontMetrics().horizontalAdvance(engine) + 1;
    if (m_state->model() == AppState::Model::Generating) {
        m_engine->setTextFormat(Qt::RichText);
        m_engine->setText(engine.toHtmlEscaped() + QString(" <span style=\"color:%1\">—</span>").arg(Theme::accentPrimary()));
    } else {
        m_engine->setTextFormat(Qt::PlainText);
        m_engine->setText(engine);
    }
    m_engine->setVisible(!engine.isEmpty());
    m_name->setText(m_name->fontMetrics().elidedText(m_nameText, Qt::ElideMiddle, qMax(40, room - engineWidth)));
    updateGeometry();
}

QSize ModelChip::sizeHint() const {
    const QSize hint = layout() ? layout()->sizeHint() : Button::sizeHint();
    return QSize(qMin(hint.width(), kMaxWidth), 32);
}

void ModelChip::resizeEvent(QResizeEvent *event) {
    Button::resizeEvent(event);
}

void ModelChip::changeEvent(QEvent *event) {
    Button::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        m_dot->setPixmap(dotPixmap());
        m_chevron->setPixmap(Theme::coloredIcon("chevron-down", QColor(Theme::textMuted()), kIcon).pixmap(kIcon, kIcon));
        applyText();
    }
}
