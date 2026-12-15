#include "panels/adaptercard.h"
#include "linkedlabel.h"
#include "textformat.h"


#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include "widgets/button.h"
#include "theme.h"
#include <QColor>
#include <QStyle>
#include <QVBoxLayout>
#include <QDateTime>
#include <QResizeEvent>

AdapterCard::AdapterCard(const QJsonObject &data, QWidget *parent, bool compact)
    : QFrame(parent)
    , m_activateButton(nullptr)
    , m_id(data.value("id").toString())
    , m_data(data)
{
    setObjectName(QStringLiteral("adapterCard"));
    setMinimumWidth(230);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(16,14,16,14);
    row->setSpacing(16);
    auto *layout = new QVBoxLayout();
    m_row = row;
    m_info = layout;
    row->addLayout(layout,1);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    // Row 1: name (Space Grotesk) + base-model badge.
    auto *nameRow = new QHBoxLayout();
    nameRow->setSpacing(8);
    auto *name = new QLabel(data.value("name").toString(m_id), this);
    name->setObjectName(QStringLiteral("cardTitle"));
    name->setWordWrap(true);
    name->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    name->setToolTip(m_id);
    nameRow->addWidget(name, 1);
    m_activeLabel = new QLabel("Active in Conversation",this);
    m_activeLabel->setObjectName("activeBadge");
    m_activeLabel->hide();
    layout->addWidget(m_activeLabel);
    layout->addLayout(nameRow);
    const QString baseModel = data.value("base_model").toString();
    if (!baseModel.isEmpty()) {
        auto *badge = new QLabel("Base model · "+baseModel, this);
        badge->setObjectName(QStringLiteral("cardMeta"));
        badge->setToolTip("Base model: " + baseModel);
        badge->setWordWrap(true);
        badge->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        layout->addWidget(badge);
    }
    const QString linked = Linked::label(data);
    if (!linked.isEmpty()) {
        auto *where = new QLabel(linked, this);
        where->setObjectName(QStringLiteral("cardMeta"));
        where->setProperty("linkedLabel", true);
        where->setToolTip(data.value("path").toString());
        where->setWordWrap(true);
        where->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        layout->addWidget(where);
    }
    const QJsonObject meta = data.value("meta").toObject();
    if (meta.value("linked").toBool() && meta.contains("base_available") && !meta.value("base_available").toBool()
            && !baseModel.isEmpty()) {
        auto *missingBase = new QHBoxLayout();
        missingBase->setSpacing(8);
        auto *note = new QLabel("Base model " + baseModel + " isn’t on this device", this);
        note->setObjectName(QStringLiteral("cardMeta"));
        note->setWordWrap(true);
        note->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        auto *find = new Button(QStringLiteral("Find base model"), this);
        find->setObjectName(QStringLiteral("cardBtn"));
        find->setAccessibleName("Find base model " + baseModel);
        m_findBaseButton = find;
        connect(find, &QPushButton::clicked, this, [this, baseModel] { emit findBaseRequested(baseModel); });
        missingBase->addWidget(note, 1);
        missingBase->addWidget(find, 0, Qt::AlignVCenter);
        layout->addLayout(missingBase);
    }

    // Row 2: rank, method pill, size, trained date.
    auto *metaRow = new QHBoxLayout();
    metaRow->setSpacing(6);
    const int rank = data.value("rank").toInt();
    if (rank > 0) {
        auto *rankLabel = new QLabel(QStringLiteral("r=%1").arg(rank), this);
        rankLabel->setObjectName(QStringLiteral("adapterPill"));
        metaRow->addWidget(rankLabel, 0, Qt::AlignVCenter);   // tags keep their own height beside taller buttons
    }
    const QString method = data.value("method").toString().toUpper();
    if (!method.isEmpty()) {
        auto *methodLabel = new QLabel(method, this);
        methodLabel->setObjectName(QStringLiteral("adapterPill"));
        metaRow->addWidget(methodLabel, 0, Qt::AlignVCenter);
    }
    auto *dot = new QLabel(QStringLiteral("·"), this);
    dot->setObjectName(QStringLiteral("cardMeta"));
    metaRow->addWidget(dot);
    auto *size = new QLabel(
        QStringLiteral("%1 MB").arg(data.value("size_mb").toDouble(), 0, 'f', 1), this);
    size->setObjectName(QStringLiteral("cardMeta"));
    metaRow->addWidget(size);
    const QString trainedAt = data.value("trained_at").toString();
    if (!trainedAt.isEmpty()) {
        auto *dateDot = new QLabel(QStringLiteral("·"), this);
        dateDot->setObjectName(QStringLiteral("cardMeta"));
        metaRow->addWidget(dateDot);
        auto *date = new QLabel(displayDate(trainedAt), this);
        date->setToolTip(trainedAt);
        date->setObjectName(QStringLiteral("cardMeta"));
        metaRow->addWidget(date);
    }
    metaRow->addStretch(1);
    layout->addLayout(metaRow);

    const auto trainingJob=data.value("training_job_id").toString();
    if (!trainingJob.isEmpty()) {
        auto *run=new Button("View run data",this); run->setObjectName("cardBtn");
        run->setAccessibleName("View training run for "+m_id);
        if (compact) {
            run->setText("Run data");
            metaRow->insertWidget(metaRow->count() - 1, run, 0, Qt::AlignVCenter);
        } else layout->addWidget(run, 0, Qt::AlignLeft);
        connect(run,&QPushButton::clicked,this,[this,trainingJob] { emit runDetailsRequested(trainingJob); });
    }

    // Row 3: activation, export and deletion actions.
    auto *btnRow = new QHBoxLayout();
    btnRow->setObjectName("libraryItemActions");
    btnRow->setSpacing(6);
    m_activateButton = new Button(QStringLiteral("Activate"), this);
    m_activateButton->setObjectName(QStringLiteral("cardPrimary"));
    m_activateButton->setCursor(Qt::PointingHandCursor);
    m_activateButton->setProperty("libraryPrimaryAction", true);   // the Library places Pin right after it
    auto *exportButton = new Button(QStringLiteral("Export"), this);
    exportButton->setObjectName(QStringLiteral("cardBtn"));
    exportButton->setCursor(Qt::PointingHandCursor);
    auto *deleteButton = new Button(QStringLiteral("Delete"), this);
    deleteButton->setObjectName(QStringLiteral("cardDanger"));
    deleteButton->setCursor(Qt::PointingHandCursor);
    btnRow->addWidget(m_activateButton);
    btnRow->addWidget(exportButton);
    btnRow->addWidget(deleteButton);
    if (compact) {
        setProperty("libraryRow", true);
        // Rows repeat: keep their actions secondary and Delete a quiet icon.
        m_activateButton->setObjectName(QStringLiteral("cardBtn"));
        deleteButton->setText(QString());
        deleteButton->setObjectName(QStringLiteral("libraryRowDelete"));
        deleteButton->setToolTip(QStringLiteral("Delete adapter…"));
        deleteButton->setFixedSize(34, 34);
        deleteButton->setProperty("themeIcon", "trash");
        deleteButton->setIcon(Theme::coloredIcon(QStringLiteral("trash"), QColor(Theme::textSecondary()), 16));
        layout->setSpacing(4);
        row->setContentsMargins(14, 10, 14, 10);
        auto *actions = new QVBoxLayout;
        m_actions = actions;
        actions->addLayout(btnRow);
        row->addLayout(actions);
    } else {
        btnRow->addStretch(1);
        layout->addLayout(btnRow);
    }

    connect(m_activateButton, &QPushButton::clicked, this, [this]() {
        emit activateRequested(this);
    });
    connect(exportButton, &QPushButton::clicked, this, [this]() {
        emit exportRequested(this);
    });
    connect(deleteButton, &QPushButton::clicked, this, [this]() {
        emit deleteRequested(this);
    });
    for (auto *label : findChildren<QLabel *>()) label->setTextFormat(Qt::PlainText);
    m_activateButton->setAccessibleName("Activate adapter "+m_id);
    exportButton->setAccessibleName("Export adapter "+m_id);
    deleteButton->setAccessibleName((Linked::isLinked(data) ? "Remove adapter " : "Delete adapter ")+m_id);
    if (Linked::isLinked(data)) {
        if (!deleteButton->text().isEmpty()) deleteButton->setText(QStringLiteral("Remove"));
        deleteButton->setToolTip(QStringLiteral("Remove from your adapters; the folder stays"));
        if (data.value("missing").toBool()) m_activateButton->setEnabled(false);
    }
}

void AdapterCard::resizeEvent(QResizeEvent *event) {
    QFrame::resizeEvent(event);
    if (!m_row || !m_actions) return;
    // Beside the info while both columns fit; below it when they would have to be squeezed (large text, small window).
    const QMargins margins = m_row->contentsMargins();
    const int needed = margins.left() + margins.right() + m_info->minimumSize().width() + m_row->spacing() + m_actions->sizeHint().width();
    const QBoxLayout::Direction direction = width() < needed ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
    if (m_row->direction() != direction) m_row->setDirection(direction);
}

void AdapterCard::setActive(bool active) {
    if (m_active == active) return;
    m_active = active;
    m_activeLabel->setVisible(active);
    setAccessibleDescription(active ? "Active in Conversation" : "Available adapter");
    setProperty("active", active);
    style()->unpolish(this);
    style()->polish(this);
    if (m_activateButton)
        m_activateButton->setText(active ? QStringLiteral("Deactivate") : QStringLiteral("Activate"));
    update();
}
