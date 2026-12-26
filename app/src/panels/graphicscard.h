#pragma once
#include <QJsonObject>
#include <QWidget>
class QLabel;

// Settings → Runtime: which graphics card this computer has, and what runs on it (GET /system/gpu).
class GraphicsCardView : public QWidget {
    Q_OBJECT
public:
    explicit GraphicsCardView(QWidget *parent = nullptr);
    void setState(const QJsonObject &state);
    // The switch beside it changes the sentence at once, before the service answers.
    void setUseGpu(bool on);
    QString cardName() const;
    QString statusText() const;

signals:
    // Whether there is a card to switch on or off.
    void cardAvailable(bool available);

private:
    void render();
    QJsonObject m_state;
    bool m_useGpu = true;
    QLabel *m_name, *m_status;
};
