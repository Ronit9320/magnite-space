#include "widgets/appstatusbar.h"
#include "widgets/uikit.h"
#include "textformat.h"
#include "appstate.h"
#include "theme.h"
#include "widgets/busydots.h"
#include "widgets/button.h"
#include "widgets/progressbar.h"

#include <QCoreApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QScreen>
#include <QVBoxLayout>
#include <QSet>
#include <QStyle>
#include <cmath>

AppStatusBar::AppStatusBar(AppState *state, QWidget *parent)
    : QWidget(parent), m_state(state) {
    setObjectName("appStatusBar");
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedHeight(28);
    m_row = new QHBoxLayout(this);
    m_row->setContentsMargins(10, 0, 10, 0);
    m_row->setSpacing(4);
    m_backendDots = new BusyDots(12, this);
    m_backendDots->setRunning(false);
    m_row->addWidget(m_backendDots);
    m_backend = makeItem("backend");
    m_restart = new Button(tr("Restart"), this);
    m_restart->setObjectName("statusRestart");
    m_restart->setFixedHeight(22);
    m_restart->setCursor(Qt::PointingHandCursor);
    m_restart->hide();
    connect(m_restart, &QPushButton::clicked, this, &AppStatusBar::restartRequested);
    m_row->addWidget(m_restart);
    // AS3: the three-dot loader beside the model while it loads.
    m_modelDots = new BusyDots(12, this);
    m_modelDots->setRunning(false);
    m_row->addWidget(m_modelDots);
    m_model = makeItem("model");
    m_activityRow = new QHBoxLayout;
    m_activityRow->setContentsMargins(0, 0, 0, 0);
    m_activityRow->setSpacing(4);
    m_row->addLayout(m_activityRow);
    m_row->addStretch(1);
    m_gpu = makeItem("gpu");
    m_version = makeItem("version");
    applyTelemetry({});
    setVersion(QCoreApplication::applicationVersion());
    connect(m_state, &AppState::changed, this, &AppStatusBar::sync);
    sync();
}

QPushButton *AppStatusBar::makeItem(const QString &kind, const QString &id) {
    auto *item = new Button(this);
    item->setObjectName("statusItem");
    item->setFlat(true);
    item->setProperty("statusKind", kind);
    item->setProperty("statusId", id);
    item->setProperty("leftAligned", true);
    item->setFixedHeight(22);
    item->setCursor(Qt::PointingHandCursor);
    item->setFocusPolicy(Qt::TabFocus);
    connect(item, &QPushButton::clicked, this, [this, item] {
        const QString kind = item->property("statusKind").toString(), id = item->property("statusId").toString();
        if (kind != "download") { emit itemActivated(kind, id); return; }
        // A download opens the small popover first; its Open Downloads goes on to Models › Downloads.
        if (!m_downloads) {
            m_downloads = new DownloadsPopover(m_state, this);
            connect(m_downloads, &DownloadsPopover::openDownloadsRequested, this, [this] { emit itemActivated("download", m_downloadId); });
        }
        m_downloadId = id;
        m_downloads->popup(item);
    });
    if (kind != "activity") m_row->addWidget(item);
    return item;
}

QString AppStatusBar::formatBytes(qint64 bytes) {
    if (bytes < 0) return {};
    const double gb = bytes / 1e9;
    if (gb >= 1) return QLocale(QLocale::English).toString(gb, 'f', gb >= 10 ? 0 : 1) + " GB";
    return QLocale(QLocale::English).toString(qRound(bytes / 1e6)) + " MB";
}

QString AppStatusBar::hardwareText(const QJsonObject &telemetry, bool compact) {
    const auto gpu = telemetry["utilization_percent"];
    const bool cpu = !gpu.isDouble() && telemetry["cpu_percent"].isDouble();
    const double percent = (cpu ? telemetry["cpu_percent"] : gpu).toDouble(-1);
    const QString unit = cpu ? QStringLiteral("CPU") : QStringLiteral("GPU");
    QString text = unit + " " + (percent >= 0 && std::isfinite(percent) ? QString::number(qMin(percent, 100.0), 'f', 0) + "%" : QStringLiteral("—"));
    const double used = telemetry["used_bytes"].toDouble(-1), total = telemetry["total_bytes"].toDouble(-1);
    if (used >= 0 && total > 0) {
        const QString kind = telemetry["kind"].toString(cpu ? "RAM" : "VRAM");
        // The full reading is the one Home and Training show; the status bar uses the short pair.
        text += QString(" · %1 %2").arg(kind, compact ? memoryShort(used, total) : memoryUse(used, total));
    }
    return text;
}

void AppStatusBar::applyTelemetry(const QJsonObject &telemetry) {
    const QString text = hardwareText(telemetry, true);
    const QString full = hardwareText(telemetry);
    m_gpu->setText(text);
    const QString detail = telemetry["detail"].toString(tr("Hardware readings"));
    m_gpu->setToolTip(full == text ? detail : full + "\n" + detail);
    m_gpu->setAccessibleName(full);
}

void AppStatusBar::setVersion(const QString &version) {
    m_version->setText(version);
    m_version->setAccessibleName(tr("Version %1").arg(version));
    m_version->setVisible(!version.isEmpty());
}

void AppStatusBar::setBackendDetail(const QString &detail) {
    m_backend->setToolTip(detail);
}

void AppStatusBar::sync() {
    // The local service.
    QString backend;
    switch (m_state->backend()) {
    case AppState::Backend::Starting: backend = tr("Starting the local service…"); break;
    case AppState::Backend::Ready: backend = tr("Backend ready"); break;
    case AppState::Backend::Reconnecting: backend = tr("Reconnecting…"); break;
    case AppState::Backend::Stopped: backend = tr("Local service stopped"); break;
    case AppState::Backend::Updating: backend = tr("Update ready, restart to install"); break;
    }
    const auto backendState = m_state->backend();
    m_backend->setText(backend);
    m_backend->setAccessibleName(tr("Local service: %1").arg(backend));
    m_backend->setProperty("tone", backendState == AppState::Backend::Ready ? "ok"
                                   : backendState == AppState::Backend::Stopped ? "error" : "busy");
    m_backendDots->setRunning(backendState == AppState::Backend::Starting || backendState == AppState::Backend::Reconnecting);
    m_restart->setVisible(backendState == AppState::Backend::Stopped);
    // B2: a status dot beside the service (the busy dots stand in while it starts or reconnects).
    const bool busy = backendState == AppState::Backend::Starting || backendState == AppState::Backend::Reconnecting;
    m_backend->setIcon(busy ? QIcon() : dot(backendState == AppState::Backend::Ready ? Theme::statusSuccess()
                                            : backendState == AppState::Backend::Stopped ? Theme::statusError() : Theme::statusWarning()));
    m_backend->setIconSize(QSize(8, 8));

    // The model.
    const auto loaded = m_state->loadedModel();
    QString model;
    switch (m_state->model()) {
    case AppState::Model::None: model = tr("No model loaded"); break;
    case AppState::Model::Loading: model = tr("Loading %1").arg(loaded.name); break;
    case AppState::Model::Loaded:
        model = loaded.name + " · " + loaded.engine + (loaded.memoryBytes > 0 ? " · " + formatBytes(loaded.memoryBytes) : QString());
        break;
    case AppState::Model::Generating: model = tr("Responding"); break;
    case AppState::Model::Failed: model = tr("Load failed"); break;   // the reason is in the tooltip and the composer
    }
    const auto modelState = m_state->model();
    m_model->setText(fontMetrics().elidedText(model, Qt::ElideMiddle, 320));
    m_model->setToolTip(modelState == AppState::Model::Failed ? tr("%1 could not be loaded: %2").arg(loaded.name, m_state->modelError()) : model);
    m_modelDots->setRunning(modelState == AppState::Model::Loading);
    // An orange dot while a reply is written, a red one when a load failed (mockup 15).
    m_model->setIcon(modelState == AppState::Model::Generating ? dot(Theme::accentPrimary())
                     : modelState == AppState::Model::Failed ? dot(Theme::statusError()) : QIcon());
    m_model->setIconSize(QSize(8, 8));
    m_model->setAccessibleName(tr("Model: %1").arg(model));
    m_model->setProperty("tone", m_state->model() == AppState::Model::Failed ? "error" : "");

    // Background work: one item per activity, only while it exists.
    QSet<QString> live;
    for (const auto &activity : m_state->activities()) {
        live.insert(activity.id);
        QPushButton *item = m_activities.value(activity.id);
        if (!item) {
            item = makeItem("activity", activity.id);
            m_activityRow->addWidget(item);
            m_activities.insert(activity.id, item);
        }
        item->setProperty("statusKind", activity.kind);
        QString text;
        if (activity.kind == "download")
            text = tr("Downloading %1").arg(activity.title) + (activity.percent >= 0 ? QString(" · %1%").arg(activity.percent) : " · " + activity.detail.toLower());
        else if (activity.kind == "indexing")
            text = tr("Indexing %1").arg(activity.title);
        else
            text = activity.title + (activity.detail.isEmpty() ? QString() : " · " + activity.detail);
        item->setText(fontMetrics().elidedText(text, Qt::ElideMiddle, 280));
        item->setToolTip(text);
        item->setAccessibleName(text);
        // B4: a dot in the work's colour: green training, orange download.
        item->setIcon(dot(activity.kind == "download" ? Theme::accentPrimary() : activity.kind == "training" ? Theme::statusSuccess()
                          : activity.kind == "blueprint" ? Theme::activityBlueprint() : Theme::comparisonSeries()));
        item->setIconSize(QSize(8, 8));
    }
    for (auto it = m_activities.begin(); it != m_activities.end();) {
        if (live.contains(it.key())) { ++it; continue; }
        it.value()->deleteLater();
        it.value()->hide();
        it = m_activities.erase(it);
    }
    for (auto *item : findChildren<QPushButton *>("statusItem")) {
        item->style()->unpolish(item);
        item->style()->polish(item);
    }
}

QStringList AppStatusBar::visibleItems() const {
    QStringList kinds;
    for (int i = 0; i < m_row->count(); ++i) {
        if (auto *layout = m_row->itemAt(i)->layout()) {
            for (int j = 0; j < layout->count(); ++j)
                if (auto *w = layout->itemAt(j)->widget(); w && !w->isHidden() && w->objectName() == "statusItem")
                    kinds << w->property("statusKind").toString();
        } else if (auto *w = m_row->itemAt(i)->widget(); w && !w->isHidden() && w->objectName() == "statusItem") {
            kinds << w->property("statusKind").toString();
        }
    }
    return kinds;
}

QIcon AppStatusBar::dot(const QString &colour) const {
    const qreal dpr = devicePixelRatioF();
    QPixmap pixmap(QSize(8, 8) * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(colour));
    painter.drawEllipse(QRectF(1, 1, 6, 6));
    return QIcon(pixmap);
}

QString AppStatusBar::itemTooltip(const QString &kind) const {
    for (auto *item : findChildren<QPushButton *>("statusItem"))
        if (!item->isHidden() && item->property("statusKind").toString() == kind) return item->toolTip();
    return {};
}

QString AppStatusBar::itemText(const QString &kind) const {
    for (auto *item : findChildren<QPushButton *>("statusItem"))
        if (!item->isHidden() && item->property("statusKind").toString() == kind) return kind == "gpu" || kind == "backend" || kind == "version" || item->toolTip().isEmpty() ? item->text() : item->toolTip();
    return {};
}


DownloadsPopover::DownloadsPopover(AppState *state, QWidget *parent)
    : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint), m_state(state) {
    setObjectName("downloadsPopover");
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedWidth(340);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(10);
    // DL8: the shared look: a small-caps heading with a divider under it, rows, an outlined action.
    auto *title = UiKit::eyebrow(tr("Downloading"), this);
    title->setProperty("popoverHeading", true);
    layout->addWidget(title);
    layout->addWidget(UiKit::hairline(Qt::Horizontal, this));
    m_rows = new QVBoxLayout;
    m_rows->setSpacing(10);
    layout->addLayout(m_rows);
    auto *open = new Button(tr("Open Downloads"), this);
    open->setObjectName("downloadsPopoverOpen");
    open->setAutoDefault(false);
    open->setProperty("outlined", true);
    connect(open, &QPushButton::clicked, this, [this] {
        hide();
        emit openDownloadsRequested();
    });
    layout->addWidget(open, 0, Qt::AlignRight);
    connect(m_state, &AppState::changed, this, [this] { if (isVisible()) render(); });
}

void DownloadsPopover::render() {
    while (auto *item = m_rows->takeAt(0)) {
        if (auto *widget = item->widget()) { widget->hide(); widget->deleteLater(); }
        delete item;
    }
    int shown = 0;
    for (const auto &activity : m_state->activities()) {
        if (activity.kind != "download") continue;
        ++shown;
        auto *row = new QWidget(this);
        row->setObjectName("downloadsPopoverRow");
        row->setProperty("activityId", activity.id);
        auto *column = new QVBoxLayout(row);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(4);
        auto *top = new QHBoxLayout;
        auto *name = new QLabel(fontMetrics().elidedText(activity.title, Qt::ElideRight, 220), row);
        name->setObjectName("downloadsPopoverName");
        name->setToolTip(activity.title);
        top->addWidget(name, 1);
        auto *percent = new QLabel(activity.percent >= 0 ? QString("%1%").arg(activity.percent) : activity.detail, row);
        percent->setObjectName("downloadsPopoverMeta");
        top->addWidget(percent);
        column->addLayout(top);
        if (activity.percent >= 0) {
            auto *bar = new ProgressBar(row);
            bar->setRange(0, 100);
            bar->setValue(qBound(0, activity.percent, 100));
            bar->setTextVisible(false);
            bar->setFixedHeight(4);
            bar->setAccessibleName(tr("Download progress for %1").arg(activity.title));
            column->addWidget(bar);
        }
        if (!activity.detail.isEmpty() && activity.percent >= 0) {
            auto *detail = new QLabel(activity.detail, row);
            detail->setObjectName("downloadsPopoverMeta");
            column->addWidget(detail);
        }
        m_rows->addWidget(row);
    }
    if (shown == 0) {
        auto *none = new QLabel(tr("Nothing is downloading."), this);
        none->setObjectName("downloadsPopoverMeta");
        m_rows->addWidget(none);
    }
    adjustSize();
}

void DownloadsPopover::popup(QWidget *anchor) {
    render();
    adjustSize();
    // Above the status bar item, its left edges in line, kept on the anchor's screen.
    QPoint at = anchor->mapToGlobal(QPoint(0, -height() - 6));
    if (auto *screen = anchor->screen()) {
        const QRect room = screen->availableGeometry();
        at.setX(qBound(room.left(), at.x(), room.right() - width()));
        at.setY(qMax(room.top(), at.y()));
    }
    move(at);
    show();
    if (auto *open = findChild<QPushButton *>("downloadsPopoverOpen")) open->setFocus(Qt::PopupFocusReason);
}
