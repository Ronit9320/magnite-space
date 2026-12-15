#pragma once
#include <QDialog>
class SettingsPanel;
class Button;

namespace Ui {
Button *dialogCloseButton(QDialog *dialog, QWidget *parent = nullptr);
}
class QPropertyAnimation;

// A modal utility window keeps the workspace and its current selection underneath.
// Paint the opaque surface explicitly: translucent native windows do not reliably
// receive the default QDialog stylesheet background on every compositor.
class QScrollArea;
class SettingsDetailDialog : public QDialog {
  public:
    explicit SettingsDetailDialog(QWidget* parent = nullptr);
    // Sizes the dialog to its content at this width: the scroll area shows everything when maxHeight allows,
    // and scrolls only when it does not (no empty band at Default, no hidden rows at Large).
    void fitToContent(QScrollArea* scroll, int width, int maxHeight);

  protected:
    void paintEvent(QPaintEvent* event) override;
};

class SettingsWindow : public QDialog {
    Q_OBJECT
  public:
    SettingsWindow(SettingsPanel* panel, QWidget* parent);
    // The same large utility window around another panel (e.g. Downloads). The panel closes it
    // through a closeRequested() signal.
    SettingsWindow(QWidget* panel, const QString& title, const QString& name, QWidget* parent);
    void openSettings();
    void openWindow() { openSettings(); }
    bool motionRunning() const;
  public slots:
    void done(int result) override;

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

  private:
    void setUp(QWidget* panel);
    void positionWindow();
    void animate(bool closing, int result = Rejected);
    QWidget* m_scrim;
    QPropertyAnimation* m_fade;
    bool m_finishing = false;
    int m_finishResult = Rejected;
    QSize m_preferred{960, 720};   // the size it opens at when the screen and the workspace allow
};
