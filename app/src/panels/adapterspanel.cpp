#include "widgets/confirmation.h"
#include "linkedlabel.h"
#include "widgets/librarydialog.h"
#include <QFileInfo>
#include "panels/adapterspanel.h"
#include "widgets/emptystate.h"
#include "widgets/edgescrollbar.h"

#include "backend_client.h"
#include "panels/adaptercard.h"

#include <QFileDialog>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include "widgets/button.h"
#include <QScrollArea>
#include <QStyle>
#include <QTimer>
#include <QPointer>
#include <QVBoxLayout>

AdaptersPanel::AdaptersPanel(QWidget *parent)
    : BasePanel("Adapters", parent)
    , m_client(nullptr)
    , m_scrollArea(nullptr)
    , m_cardLayout(nullptr)
    , m_cardHost(nullptr)
    , m_emptyState(nullptr)
    , m_statusLabel(nullptr)
{
    setupUi();
}

QWidget *AdaptersPanel::makeCardHost() {
    m_cardHost = new QWidget(this);
    m_cardLayout = new QVBoxLayout(m_cardHost);
    m_cardLayout->setContentsMargins(2, 2, 2, 2);
    m_cardLayout->setAlignment(Qt::AlignTop);
    m_cardLayout->setSpacing(8);
    m_cardHost->setLayout(m_cardLayout);
    return m_cardHost;
}

void AdaptersPanel::setupUi() {
    auto *layout = contentLayout();

    auto *toolbarHost = new QWidget(this);
    toolbarHost->setObjectName("adapterRegistryToolbar");
    auto *toolbar = new QHBoxLayout(toolbarHost);
    toolbar->setContentsMargins(0, 0, 0, 0);
    auto *rackLabel = new QLabel("ADAPTER REGISTRY",this);
    rackLabel->setObjectName("heroKicker");
    toolbar->addWidget(rackLabel);
    toolbar->addStretch();
    auto *refreshButton = new Button("Refresh registry",this);
    auto *importButton = new Button("Import archive…",this);
    importButton->setObjectName("primaryBtn");
    toolbar->addWidget(refreshButton);
    toolbar->addWidget(importButton);
    layout->addWidget(toolbarHost);
    connect(refreshButton,&QPushButton::clicked,this,&AdaptersPanel::refresh);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setObjectName("cardScroll");
    m_scrollArea->viewport()->setAutoFillBackground(false);
    m_scrollArea->setWidget(makeCardHost());
    m_scrollArea->setVisible(false);
    layout->addWidget(m_scrollArea, 1);
    EdgeScrollBar::attach(m_scrollArea);

    m_emptyState = new EmptyState("layers", "No adapters yet",
                                  "Train one in Training, or import an adapter archive.", this);
    layout->addWidget(m_emptyState, 1);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName("statusLabel");
    m_statusLabel->setTextFormat(Qt::PlainText);
    m_statusLabel->setWordWrap(true);
    layout->addWidget(m_statusLabel);


    connect(importButton, &QPushButton::clicked, this, &AdaptersPanel::onImportAdapter);
}

void AdaptersPanel::useLibraryWorkspace() {
    m_embedded = true;
    auto *scrollBody = new QWidget;
    auto *rows = new QVBoxLayout(scrollBody);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(0);
    m_scrollArea->takeWidget();
    rows->addWidget(m_cardHost, 0, Qt::AlignTop);
    rows->addStretch();
    m_scrollArea->setWidget(scrollBody);
    m_cardHost->setObjectName("libraryListSurface");
    m_cardLayout->setContentsMargins(1, 1, 1, 1);
    m_cardLayout->setSpacing(0);
    embedInWorkspace();
    findChild<QWidget *>("adapterRegistryToolbar")->hide();
}

void AdaptersPanel::setBackendClient(BackendClient *client) {
    m_client = client;
    if (client && client->isReady()) {
        refresh();
    }
}

void AdaptersPanel::refresh() {
    if (!m_client || !m_client->isReady()) {
        setStatus("Backend not connected.");
        return;
    }
    loadActiveAdapter();
    m_client->get("/adapters", [this](int status, const QJsonDocument &doc) {
        if (status != 200) {
            setStatus(QString("Failed to load adapters (HTTP %1).").arg(status), "error");
            return;
        }
        clearCards();
        const QJsonArray arr = doc.array();
        for (const auto &value : arr) {
            if (!value.isObject()) continue;
            const QJsonObject adapter = value.toObject();
            auto *card = new AdapterCard(adapter, m_cardHost, m_embedded);
            connect(card, &AdapterCard::findBaseRequested, this, &AdaptersPanel::openModelRequested);
            connect(card, &AdapterCard::runDetailsRequested, this, &AdaptersPanel::runDetailsRequested);
            connect(card, &AdapterCard::activateRequested, this, &AdaptersPanel::onActivate);
            connect(card, &AdapterCard::exportRequested, this, &AdaptersPanel::onExportAdapter);
            connect(card, &AdapterCard::deleteRequested, this, &AdaptersPanel::onDeleteAdapter);
            card->setActive(card->id() == m_activeAdapterId);
            m_cardLayout->addWidget(card);
            m_cards.append(card);
        }
        m_cardLayout->invalidate();
        m_cardHost->updateGeometry();
        applyReveal();

        const bool hasAdapter = !arr.isEmpty();
        m_scrollArea->setVisible(hasAdapter);
        m_emptyState->setVisible(!hasAdapter);
        // The empty state and the list header already say how many there are;
        // the status line only adds what to do next.
        if (!hasAdapter) setStatus(QString());
        else if (m_activeAdapterId.isEmpty()) setStatus("Activate an adapter to use it in Conversation.");
        else setStatus("The marked adapter is active in Conversation.");
        emit registryRefreshed();
    });
}

void AdaptersPanel::loadActiveAdapter() {
    if (!m_client || !m_client->isReady()) return;
    m_client->get("/inference/status", [this](int status, const QJsonDocument &doc) {
        const QString id = (status == 200) ? doc.object()["active_adapter_id"].toString()
                                           : QString();
        if (m_activeAdapterId != id) {
            m_activeAdapterId = id;
            refresh();
        }
    });
}

void AdaptersPanel::onActivate(AdapterCard *card) {
    if (!card || !m_client || !m_client->isReady() || !isEnabled()) return;
    const QString id = card->id();
    const bool willActivate = (id != m_activeAdapterId);
    QJsonObject body;
    body["adapter_id"] = willActivate ? id : "";
    setEnabled(false);
    setStatus(willActivate ? "Activating adapter (loading base model + PEFT weights)..."
                           : "Clearing active adapter...");
    m_client->post("/inference/adapter", body, [this, id](int status, const QJsonDocument &doc) {
        setEnabled(true);
        if (status == 200) {
            const QJsonObject obj = doc.object();
            m_activeAdapterId = obj["active_adapter_id"].toString();
            setStatus(obj.isEmpty() || obj["active_adapter_id"].isUndefined()
                          ? "Adapter cleared."
                          : QString("Active adapter: %1").arg(obj["active_adapter"].toString()));
            refresh();
            emit adapterActivated();
        } else {
            const QString err = doc.object().contains("detail")
                                    ? doc.object()["detail"].toString()
                                    : QString("HTTP %1").arg(status);
            setStatus("Activate failed: " + err, "error");
        }
    });
}

void AdaptersPanel::onDeleteAdapter(AdapterCard *card) {
    const QString id = card ? card->id() : QString();
    if (id.isEmpty() || !m_client || !m_client->isReady()) return;
    if (Linked::isLinked(card->data())) {
        const QString folder = Linked::shortPath(Linked::folderOf(card->data()));
        if (!Ui::confirmRemoval(this, "Remove adapter?", "Remove “" + id + "” from your adapters?\n\nIts folder stays in "
                                + folder + ", and later scans leave it out.", "Remove")) return;
    } else if (!Ui::confirmRemoval(this,"Delete adapter?","Delete “"+id+"” and its local weights? Export a copy first if you want to keep it.")) return;
    m_client->remove("/adapters/" + id, [this, id](int status, const QJsonDocument &) {
        if (status == 204 || status == 404) {
            if (status == 204) emit adapterActivity(id, "Removal", "Completed");
            if (m_activeAdapterId == id) {
                m_activeAdapterId.clear();
                emit adapterActivated();
            }
            refresh();
        } else {
            setStatus(QString("Delete failed (HTTP %1).").arg(status), "error");
        }
    });
}

void AdaptersPanel::onExportAdapter(AdapterCard *card) {
    const QString id = card ? card->id() : QString();
    if (id.isEmpty() || !m_client || !m_client->isReady() || !isEnabled()) return;
    QString destination = QFileDialog::getSaveFileName(this,"Export adapter",
        QFileInfo(id).fileName()+".zip","Adapter archive (*.zip)");
    if (destination.isEmpty()) return;
    setEnabled(false);
    setStatus("Preparing adapter archive…");
    m_client->post(QString("/adapters/export/%1").arg(id), QJsonObject(),
        [this,destination](int status,const QJsonDocument &doc) {
            if (status != 200) {
                setEnabled(true);
                setStatus(QString("Export failed (HTTP %1). Your destination file was not changed.").arg(status),"error");
                return;
            }
            setStatus("Saving adapter archive…");
            m_client->download(doc.object()["download_path"].toString(),destination,
                [this,destination](const QString &error) {
                    setEnabled(true);
                    setStatus(error.isEmpty() ? "Adapter exported to "+destination : "Export failed: "+error,
                              error.isEmpty() ? "ok" : "error");
                });
        });
}

void AdaptersPanel::onImportAdapter() {
    if (!m_client || !m_client->isReady()) {
        setStatus("Connect to the local service before importing an adapter.", "error");
        return;
    }
    const auto path = Ui::chooseLibraryImport(this, "Import adapter",
        "Choose a Magnite Space adapter export. The archive includes the weights and the base model information.",
        "Magnite Space adapter (*.zip)", "zip");
    if (path.isEmpty()) return;
    QJsonObject body;
    body["path"] = path;
    setStatus("Importing adapter...");
    m_client->post("/adapters/import", body, [this](int status, const QJsonDocument &doc) {
        if (status == 201) {
            const QJsonObject obj = doc.object();
            emit adapterActivity(obj["name"].toString(), "Import", "Completed");
            setStatus(QString("Imported adapter '%1'.").arg(obj["name"].toString()));
            refresh();
        } else {
            const QString err = doc.object().contains("detail")
                                    ? doc.object()["detail"].toString()
                                    : QString("HTTP %1").arg(status);
            setStatus("Import failed: " + err, "error");
        }
    });
}

void AdaptersPanel::clearCards() {
    while (QLayoutItem *item = m_cardLayout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->hide();             // stop painting immediately
            w->setParent(nullptr); // detach from host so it can't overlap new cards
            w->deleteLater();
        }
        delete item;
    }
    m_cards.clear();
    m_cardLayout->invalidate();
    m_cardHost->updateGeometry();
}

void AdaptersPanel::setStatus(const QString &text, const QString &tone) {
    m_statusLabel->setText(text);
    applyStatusTone(m_statusLabel, tone);
}

void AdaptersPanel::reveal(const QString &id) {
    m_revealId = id;
    applyReveal();
}

void AdaptersPanel::applyReveal() {
    if (m_revealId.isEmpty()) return;
    for (auto *card : m_cards) {
        if (card->id() != m_revealId) continue;
        for (auto *other : m_cards) { other->setProperty("searchHit", other == card); other->style()->unpolish(other); other->style()->polish(other); }
        QPointer<QWidget> target(card);
        QTimer::singleShot(0, this, [this, target] { if (target) m_scrollArea->ensureWidgetVisible(target, 0, 24); });
        return;
    }
}
