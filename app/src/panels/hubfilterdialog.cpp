#include "panels/hubfilterdialog.h"

#include "modelfacts.h"
#include "widgets/uikit.h"
#include "widgets/button.h"
#include "widgets/toggleswitch.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

QStringList HubFilters::taskTags() {
    return {"text-generation", "image-text-to-text", "feature-extraction", "text-ranking",
            "automatic-speech-recognition", "text-to-image"};
}

QString HubFilters::taskName(const QString &tag) {
    static const QHash<QString, QString> names{
        {"text-generation", "Text generation"}, {"image-text-to-text", "Image + text"},
        {"feature-extraction", "Embeddings"}, {"text-ranking", "Reranking"},
        {"automatic-speech-recognition", "Speech recognition"}, {"text-to-image", "Text to image"}};
    if (names.contains(tag)) return names.value(tag);
    QString name = tag;
    name.replace('-', ' ');
    if (!name.isEmpty()) name[0] = name[0].toUpper();
    return name;
}

QList<QPair<QString, QString>> HubFilters::sizeBands() {
    return {{"under1", "Under 1B"}, {"1to4", "1B to 4B"}, {"4to9", "4B to 9B"}, {"9to20", "9B to 20B"}, {"20up", "20B and up"}};
}

bool HubFilters::commercialLicense(const QString &license) {
    const QString id = license.toLower();
    if (id.contains("-nc") || id.contains("-nd")) return false;
    return QStringList{"apache-2.0", "mit", "bsd-2-clause", "bsd-3-clause", "cc0-1.0", "cc-by-4.0", "cc-by-3.0",
                       "cc-by-sa-4.0", "openrail", "bigscience-openrail-m", "creativeml-openrail-m", "isc", "unlicense",
                       "mpl-2.0", "artistic-2.0", "bsl-1.0", "zlib", "gpl-3.0", "lgpl-3.0", "agpl-3.0"}.contains(id);
}

namespace {
bool inBand(const QString &band, double parameters) {
    const double b = parameters / 1e9;
    if (band == "under1") return b < 1;
    if (band == "1to4") return b >= 1 && b < 4;
    if (band == "4to9") return b >= 4 && b < 9;
    if (band == "9to20") return b >= 9 && b < 20;
    return b >= 20;
}
}

bool HubFilters::keeps(const QJsonObject &model, double available) const {
    if (!formats.isEmpty()) {
        bool any = false;
        for (const auto &format : model.value("formats").toArray()) any |= formats.contains(format.toString());
        if (!any) return false;
    }
    if (!sizes.isEmpty()) {
        const double parameters = model.value("parameters").toDouble();
        if (!(parameters > 0)) return false;
        bool any = false;
        for (const auto &band : sizes) any |= inBand(band, parameters);
        if (!any) return false;
    }
    if (commercial && !commercialLicense(model.value("license").toString())) return false;
    if (noSignUp && model.value("gated").toBool()) return false;
    if (fits) {
        const auto fit = ModelFacts::memoryFit(ModelFacts::cardMemoryNeeded(model), available);
        if (fit != ModelFacts::Fit::Fits && fit != ModelFacts::Fit::Tight) return false;
    }
    return true;
}

int HubFilters::activeCount(const QString &defaultTask) const {
    return int(task != defaultTask) + int(!formats.isEmpty()) + int(!sizes.isEmpty()) + int(commercial) + int(noSignUp) + int(fits);
}

QString HubFilters::summary() const {
    QStringList parts;
    if (!task.isEmpty()) parts << taskName(task);
    for (const auto &format : QStringList{"gguf", "safetensors"})
        if (formats.contains(format)) parts << (format == "gguf" ? QStringLiteral("GGUF") : QStringLiteral("Safetensors"));
    for (const auto &band : sizeBands()) if (sizes.contains(band.first)) parts << band.second;
    if (commercial) parts << "commercial use";
    if (noSignUp) parts << "no sign-up";
    if (fits) parts << "fits this computer";
    return parts.join(" · ");
}

HubFilterDialog::HubFilterDialog(const HubFilters &filters, const QString &defaultTask, const QString &hardware,
                                 Counter counter, QWidget *parent)
    : SettingsDetailDialog(parent), m_filters(filters), m_opened(filters), m_defaultTask(defaultTask),
      m_counter(std::move(counter)) {
    setObjectName("hubFilterDialog");
    setWindowTitle("Filter models");
    setMinimumWidth(520);
    // G5: header | body | footer, split by edge-to-edge dividers.
    const UiKit::DialogBands bands = UiKit::dialogBands(this);
    auto *layout = bands.body;
    auto *title = new QLabel("Filter models", bands.headerWidget);
    title->setObjectName("hubDialogTitle");
    bands.header->addWidget(title, 1);
    bands.header->addWidget(Ui::dialogCloseButton(this, bands.headerWidget));

    // A titled group of chips, at most perRow to a line.
    auto group = [this, layout](const QString &name, const QList<QPair<QString, QString>> &chips, int perRow = 6) {
        layout->addSpacing(6);
        auto *caption = new QLabel(name, this);
        caption->setObjectName("hubFilterGroup");
        layout->addWidget(caption);
        QHBoxLayout *row = nullptr;
        for (int index = 0; index < chips.size(); ++index) {
            if (index % perRow == 0) {
                if (row) row->addStretch();
                auto *host = new QWidget(this);
                row = new QHBoxLayout(host);
                row->setContentsMargins(0, 0, 0, 0);
                row->setSpacing(6);
                layout->addWidget(host);
            }
            const auto &chip = chips[index];
            auto *button = new QPushButton(chip.second, row->parentWidget());
            button->setObjectName("hubFilterChip");
            button->setCheckable(true);
            button->setAutoDefault(false);
            button->setCursor(Qt::PointingHandCursor);
            button->setProperty("filterGroup", name);
            button->setProperty("filterValue", chip.first);
            button->setAccessibleName(name + ": " + chip.second);
            row->addWidget(button);
            m_chips << button;
            connect(button, &QPushButton::clicked, this, [this, button, name](bool checked) {
                const QString value = button->property("filterValue").toString();
                if (name == "Task") m_filters.task = checked ? value : QString();
                else if (name == "Format") { if (checked) m_filters.formats.insert(value); else m_filters.formats.remove(value); }
                else if (name == "Size") { if (checked) m_filters.sizes.insert(value); else m_filters.sizes.remove(value); }
                else if (value == "commercial") m_filters.commercial = checked;
                else m_filters.noSignUp = checked;
                sync();
            });
        }
        if (row) row->addStretch();
    };
    QList<QPair<QString, QString>> tasks;
    for (const auto &tag : HubFilters::taskTags()) tasks.append({tag, HubFilters::taskName(tag)});
    if (!m_filters.task.isEmpty() && !HubFilters::taskTags().contains(m_filters.task))
        tasks.append({m_filters.task, HubFilters::taskName(m_filters.task)});
    group("Task", tasks, 3);
    group("Format", {{"gguf", "GGUF"}, {"safetensors", "Safetensors"}});
    group("Size", HubFilters::sizeBands());
    group("License", {{"commercial", "Commercial use allowed"}, {"nosignup", "No sign-up needed"}});

    // F3: a bordered card, the label and this computer's hardware on the left, the switch on the right.
    layout->addSpacing(12);
    auto *fitCard = new QFrame(this);
    fitCard->setObjectName("hubFilterFitCard");
    auto *fitRow = new QHBoxLayout(fitCard);
    fitRow->setContentsMargins(14, 10, 14, 10);
    fitRow->setSpacing(12);
    auto *fitText = new QVBoxLayout;
    fitText->setSpacing(2);
    auto *fitLabel = new QLabel("Only models that fit this computer", fitCard);
    fitLabel->setObjectName("hubFilterFitLabel");
    fitText->addWidget(fitLabel);
    // The hardware line opens every reading for this computer (it used to sit on Discover's summary line).
    auto *device = new QPushButton(hardware.isEmpty() ? QStringLiteral("This computer's memory has not been read yet.") : hardware, fitCard);
    device->setObjectName("hubFilterDevice");   // a quiet link: styled in console.qss
    device->setAutoDefault(false);
    device->setCursor(Qt::PointingHandCursor);
    device->setToolTip("Every reading for this computer");
    device->setAccessibleName("Device details: " + device->text());
    connect(device, &QPushButton::clicked, this, &HubFilterDialog::deviceDetailsRequested);
    fitText->addWidget(device, 0, Qt::AlignLeft);
    fitRow->addLayout(fitText, 1);
    m_fits = new ToggleSwitch(QString(), fitCard);
    m_fits->setObjectName("hubFilterFits");
    m_fits->setAccessibleName("Only models that fit this computer");
    connect(m_fits, &QCheckBox::toggled, this, [this](bool on) { m_filters.fits = on; sync(); });
    fitRow->addWidget(m_fits, 0, Qt::AlignVCenter);
    layout->addWidget(fitCard);

    auto *buttons = bands.footer;
    auto *reset = new Button("Reset", this);
    reset->setObjectName("hubFilterReset");
    reset->setAutoDefault(false);
    reset->setProperty("outlined", true);
    connect(reset, &QPushButton::clicked, this, [this] {
        m_filters = HubFilters{};
        m_filters.task = m_defaultTask;
        sync();
    });
    buttons->addWidget(reset);
    buttons->addStretch();
    auto *cancel = new Button("Cancel", this);
    cancel->setAutoDefault(false);
    cancel->setObjectName("hubFilterCancel");
    cancel->setProperty("outlined", true);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(cancel);
    m_show = new Button({}, this);
    m_show->setObjectName("hubFilterShow");
    m_show->setProperty("primary", true);
    m_show->setProperty("quietFocus", true);   // focused on opening, it keeps the accent fill (F4); keyboard focus still shows
    m_show->setDefault(true);
    connect(m_show, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(m_show);
    sync();
}

void HubFilterDialog::sync() {
    for (auto *chip : m_chips) {
        const QString group = chip->property("filterGroup").toString(), value = chip->property("filterValue").toString();
        const bool on = group == "Task" ? m_filters.task == value
            : group == "Format" ? m_filters.formats.contains(value)
            : group == "Size" ? m_filters.sizes.contains(value)
            : value == "commercial" ? m_filters.commercial : m_filters.noSignUp;
        chip->setChecked(on);
    }
    {
        const QSignalBlocker block(m_fits);
        m_fits->setChecked(m_filters.fits);
    }
    // Another task is a new Hub search: what it finds is not known until it runs.
    if (m_filters.task != m_opened.task || !m_counter) {
        m_show->setText("Show models");
        return;
    }
    const int count = m_counter(m_filters);
    m_show->setText(count == 1 ? QStringLiteral("Show 1 model") : "Show " + QLocale().toString(count) + " models");
}
