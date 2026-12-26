#include "panels/graphicscard.h"

#include <QLabel>
#include <QVBoxLayout>

GraphicsCardView::GraphicsCardView(QWidget *parent) : QWidget(parent) {
    setObjectName("graphicsCardView");
    auto *body = new QVBoxLayout(this);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(4);
    const auto line = [&](const char *name) {
        auto *label = new QLabel(this);
        label->setObjectName(name);
        label->setTextFormat(Qt::PlainText);   // the card's name comes from its driver
        label->setWordWrap(true);
        body->addWidget(label);
        return label;
    };
    m_name = line("settingsRowTitle");
    m_status = line("settingsHint");
    render();
}

void GraphicsCardView::setState(const QJsonObject &state) {
    m_state = state;
    render();
    emit cardAvailable(m_state["card"].isObject());
}

void GraphicsCardView::setUseGpu(bool on) {
    m_useGpu = on;
    render();
}

QString GraphicsCardView::cardName() const { return m_name->text(); }
QString GraphicsCardView::statusText() const { return m_status->text(); }

void GraphicsCardView::render() {
    if (m_state.isEmpty()) {
        m_name->setText("Graphics card");
        m_status->setText("Checking this computer…");
        return;
    }
    if (!m_state["card"].isObject()) {
        m_name->setText("No supported graphics card found");
        m_status->setText("Models run on the processor.");
        return;
    }
    m_name->setText(m_state["card"].toObject()["name"].toString("Graphics card"));
    const QString llama = m_state["llama"].toString();
    // "cpu" with the switch on in the service means this installation cannot use the card at all.
    const bool unsupported = llama == "cpu" && m_state["use_gpu"].toBool(true) && !m_state["restart_needed"].toBool();
    if (unsupported)
        m_status->setText("GGUF chat runs on the processor. This installation cannot use this card.");
    else if (!m_useGpu)
        m_status->setText("Switched off. GGUF chat runs on the processor.");
    else if (m_state["restart_needed"].toBool())
        m_status->setText("Restart Magnite Space to use this card.");
    else
        m_status->setText(QString("GGUF chat runs on this card%1.")
                              .arg(llama == "vulkan" ? " (Vulkan)" : llama == "cuda" ? " (CUDA)" : llama == "metal" ? " (Metal)" : ""));
}
