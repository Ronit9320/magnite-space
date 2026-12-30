#include "widgets/systemdialog.h"

#include "textformat.h"
#include "widgets/button.h"
#include "widgets/edgescrollbar.h"
#include "widgets/progressbar.h"
#include "widgets/uikit.h"

#include <QCoreApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>

namespace {
constexpr int kWidth = 480;

QString percentText(double percent) {
    return percent < 0 ? QString() : QString::number(qRound(qMin(percent, 100.0))) + QStringLiteral("%");
}
}

SystemDialog::SystemDialog(QWidget *parent) : SettingsDetailDialog(parent) {
    setObjectName("systemDialog");
    setWindowTitle(tr("System"));
    auto bands = UiKit::dialogBands(this);
    auto *title = new QLabel(windowTitle(), bands.headerWidget);
    title->setObjectName("hubDialogTitle");
    bands.header->addWidget(title, 1);
    bands.header->addWidget(Ui::dialogCloseButton(this, bands.headerWidget));

    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName("cardScroll");
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->viewport()->setAutoFillBackground(false);
    auto *content = new QWidget;
    m_body = new QVBoxLayout(content);
    m_body->setContentsMargins(0, 0, 0, 0);
    m_body->setSpacing(8);
    m_scroll->setWidget(content);
    EdgeScrollBar::attach(m_scroll);
    bands.body->addWidget(m_scroll);

    m_gpuName = section(tr("Graphics card"));
    addRow("gpu", tr("Load"), true);
    addRow("vram", tr("VRAM"), true);
    addRow("thermal", tr("Temperature"));
    m_cpuName = section(tr("Processor and memory"));
    addRow("cpu", tr("Load"), true);
    addRow("ram", tr("RAM"), true);
    addRow("disk", tr("Disk"), true);
    section(tr("Software"))->hide();
    addRow("app", tr("Magnite Space"));
    addRow("system", tr("Operating system"));
    addRow("python", tr("Python"));
    addRow("llamacpp", tr("llama.cpp"));
    addRow("torch", tr("PyTorch"));
    addRow("vllm", tr("vLLM"));
    m_body->addStretch(1);

    auto *graphics = new Button(tr("Graphics card settings"), this);
    graphics->setObjectName("systemGraphicsSettings");
    graphics->setAutoDefault(false);
    connect(graphics, &QPushButton::clicked, this, [this] { close(); emit graphicsSettingsRequested(); });
    auto *done = new Button(tr("Close"), this);
    done->setAutoDefault(false);
    connect(done, &QPushButton::clicked, this, &QDialog::close);
    bands.footer->addWidget(graphics);
    bands.footer->addStretch(1);
    bands.footer->addWidget(done);
    render();
}

QLabel *SystemDialog::section(const QString &title) {
    if (m_body->count()) m_body->addSpacing(12);
    m_body->addWidget(UiKit::eyebrow(title, m_scroll->widget()));
    auto *name = new QLabel(m_scroll->widget());
    name->setObjectName("hubValue");
    name->setTextFormat(Qt::PlainText);
    name->setWordWrap(true);
    m_body->addWidget(name);
    return name;
}

void SystemDialog::addRow(const QString &key, const QString &caption, bool bar) {
    Row row;
    row.frame = new QWidget(m_scroll->widget());
    auto *layout = new QVBoxLayout(row.frame);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    auto *line = new QHBoxLayout;
    line->setSpacing(12);
    row.caption = new QLabel(caption, row.frame);
    row.caption->setObjectName("homeMeterCaption");
    row.value = new QLabel(row.frame);
    row.value->setObjectName("homeMeterValue");
    row.value->setTextFormat(Qt::PlainText);
    row.value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    line->addWidget(row.caption);
    line->addWidget(row.value, 1);
    layout->addLayout(line);
    if (bar) {
        row.bar = new ProgressBar(row.frame);
        row.bar->setTextVisible(false);
        row.bar->setRange(0, 100);
        row.bar->setFixedHeight(5);
        row.bar->setAccessibleName(caption);
        layout->addWidget(row.bar);
    }
    m_body->addWidget(row.frame);
    m_rows.insert(key, row);
}

void SystemDialog::setRow(const QString &key, const QString &text, double percent) {
    const Row row = m_rows.value(key);
    row.value->setText(text);
    row.frame->setVisible(!text.isEmpty());
    if (!row.bar) return;
    row.bar->setVisible(percent >= 0);
    row.bar->setValue(qBound(0, qRound(percent), 100));
}

QString SystemDialog::value(const QString &key) const {
    const Row row = m_rows.value(key);
    return row.frame && !row.frame->isHidden() ? row.value->text() : QString();
}

void SystemDialog::setTelemetry(const QJsonObject &telemetry) { m_telemetry = telemetry; render(); }
void SystemDialog::setCapabilities(const QJsonObject &report) { m_report = report; render(); }

void SystemDialog::render() {
    const auto &live = m_telemetry;
    const auto share = [](double used, double total) { return used >= 0 && total > 0 ? used * 100 / total : -1; };

    // The card: live readings when there are any, otherwise what the start-up check found.
    const bool card = isGraphicsCard(live["accelerator"].toString());
    const auto found = m_report["gpus"].toArray().first().toObject();
    m_gpuName->setText(card ? live["device"].toString() : !found.isEmpty() ? found["name"].toString()
                       : m_report.isEmpty() ? tr("Reading…") : tr("No supported graphics card detected"));
    const double load = card ? live["utilization_percent"].toDouble(-1) : -1;
    setRow("gpu", percentText(load), load);
    const double vramUsed = card ? live["used_bytes"].toDouble(-1) : -1;
    const double vram = card ? live["total_bytes"].toDouble(-1) : found["vramBytes"].toDouble(-1);
    setRow("vram", vramUsed >= 0 && vram > 0 ? memoryUse(vramUsed, vram) : vram > 0 ? formatBytes(qint64(vram)) : QString(),
           share(vramUsed, vram));
    const bool warmth = live["temperature_c"].isDouble(), power = live["power_w"].isDouble();
    QStringList thermal;
    if (warmth) thermal << QString::number(qRound(live["temperature_c"].toDouble())) + QStringLiteral("°C");
    if (power) thermal << QString::number(qRound(live["power_w"].toDouble())) + QStringLiteral(" W");
    m_rows["thermal"].caption->setText(warmth && power ? tr("Temperature · power") : power ? tr("Power") : tr("Temperature"));
    setRow("thermal", thermal.join(" · "));

    const auto cpu = m_report["cpu"].toObject();
    const int threads = cpu["logicalCores"].toInt(live["cpu_count"].toInt());
    const QString name = cpu["name"].toString(card ? QString() : live["device"].toString());
    m_cpuName->setText(name + (threads > 0 ? (name.isEmpty() ? QString() : QStringLiteral(" · ")) + countOf(threads, "thread") : QString()));
    m_cpuName->setVisible(!m_cpuName->text().isEmpty());
    const double busy = live["cpu_percent"].toDouble(-1);
    setRow("cpu", percentText(busy), busy);
    const auto memory = m_report["memory"].toObject();
    const double ram = live["ram_total_bytes"].toDouble(memory["totalBytes"].toDouble(-1));
    const double ramUsed = live["ram_used_bytes"].toDouble(
        memory["availableBytes"].isDouble() ? ram - memory["availableBytes"].toDouble() : -1);
    setRow("ram", ram <= 0 ? QString() : ramUsed >= 0 ? memoryUse(ramUsed, ram) : formatBytes(qint64(ram)), share(ramUsed, ram));
    const auto disk = m_report["disk"].toObject();
    const double free = disk["appHomeFreeBytes"].toDouble(-1), size = disk["appHomeTotalBytes"].toDouble(-1);
    setRow("disk", free < 0 ? QString() : size > 0 ? tr("%1 free of %2").arg(formatBytes(qint64(free)), formatBytes(qint64(size)))
                                          : tr("%1 free").arg(formatBytes(qint64(free))), free >= 0 ? share(size - free, size) : -1);

    const auto platform = m_report["platform"].toObject();
    setRow("app", QCoreApplication::applicationVersion());
    setRow("system", QStringList{platform["system"] == "Darwin" ? QStringLiteral("macOS") : platform["system"].toString(), platform["machine"].toString()}.join(' ').trimmed());
    setRow("python", platform["python"].toString());
    const auto engines = m_report["engines"].toObject();
    // "0.3.35 · CUDA": the version, then what the engine computes on.
    const auto engine = [&](const QString &key, const QString &device) {
        const auto entry = engines[key].toObject();
        if (m_report.isEmpty()) return QString();
        const QString version = entry["version"].toString();
        if (version.isEmpty()) return tr("Not installed");
        return device.isEmpty() ? version : version + QStringLiteral(" · ") + (device == "cpu" ? tr("processor only") : device.toUpper());
    };
    setRow("llamacpp", engine("llamacpp", engines["llamacpp"]["backend"].toString()));
    const QString build = engines["torch"]["build"].toString();
    setRow("torch", engine("torch", build == "unknown" || build == "missing" ? QString() : build));
    setRow("vllm", engine("vllm", {}));

    QString shown = m_gpuName->text() + '|' + m_cpuName->text();
    for (const auto &key : {"gpu", "vram", "thermal", "cpu", "ram", "disk", "app", "system", "python", "llamacpp", "torch", "vllm"})
        shown += value(key).isEmpty() ? '0' : '1';
    if (shown != m_shown) { m_shown = shown; if (isVisible()) fit(); }
}

void SystemDialog::fit() {
    const int room = parentWidget() ? parentWidget()->window()->height() - 40 : screen()->availableGeometry().height() - 80;
    fitToContent(m_scroll, kWidth, qMax(320, room));
}

void SystemDialog::showEvent(QShowEvent *event) {
    fit();
    SettingsDetailDialog::showEvent(event);
}
