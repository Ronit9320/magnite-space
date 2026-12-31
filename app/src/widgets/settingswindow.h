#pragma once
#include <QDialog>
#include <QPointer>
#include <QShortcut>
class SettingsPanel;
class Button;

namespace Ui {
Button *dialogCloseButton(QDialog *dialog, QWidget *parent = nullptr);
}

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

// A large dialog drawn inside the workspace window, over a scrim. It is deliberately not a window of its own:
// Qt cannot tell a Wayland compositor "no title bar", and some then put theirs above this frame.
class SettingsWindow : public QDialog {
    Q_OBJECT
  public:
    SettingsWindow(SettingsPanel* panel, QWidget* parent);
    // The same large utility window around another panel (e.g. Downloads). The panel closes it
    // through a closeRequested() signal.
    SettingsWindow(QWidget* panel, const QString& title, const QString& name, QWidget* parent);
    void openSettings();
    void openWindow() { openSettings(); }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool focusNextPrevChild(bool next) override;

  private:
    void setUp(QWidget* panel);
    void positionWindow();
    void focusInside();
    void keepFocus(QWidget* now);
    QWidget* m_scrim;
    QSize m_preferred{840, 620};   // the size it opens at when the workspace allows
    // While open, the workspace behind behaves as behind a modal window.
    QList<QPointer<QShortcut>> m_heldShortcuts;
    QPointer<QWidget> m_lastFocus;     // inside this dialog
    QPointer<QWidget> m_returnFocus;   // in the workspace
};
