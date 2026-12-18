#pragma once
#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

class QLabel;

// The one loading indicator: three accent dots turning once every 1.2 s. Used wherever work has
// no known end; determinate bars are kept for downloads, training steps and uploads.
class BusyDots : public QWidget {
    Q_OBJECT
public:
    explicit BusyDots(int diameter = 20, QWidget *parent = nullptr);
    // Running dots are shown and turn (still with reduced motion); stopped dots hide themselves.
    void setRunning(bool running);
    bool isRunning() const { return m_running; }

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void updateTimer();
    QTimer m_timer;
    QElapsedTimer m_elapsed;
    bool m_running = true;
};

// BusyDots(16) beside a line naming the work ("Indexing handbook.pdf…"); hidden when stopped.
class BusyMessage : public QWidget {
    Q_OBJECT
public:
    explicit BusyMessage(QWidget *parent = nullptr);
    void start(const QString &text);
    void stop();
    QString text() const;

private:
    BusyDots *m_dots;
    QLabel *m_text;
};
