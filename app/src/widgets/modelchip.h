#pragma once
#include "widgets/button.h"

class AppState;
class BusyDots;
class QLabel;
class QMenu;

// The title bar's model chip: the one place that shows, and changes, the model the app talks to.
// "No model loaded" · "Loading <name>…" (busy dots) · "<name> · <engine>[ · <adapter>]" · "Load failed".
// Drawn as a status dot, the name, the engine (and adapter) muted beside it, and a chevron.
// Loaded: a menu to switch model, change adapter or engine, or unload; otherwise a click asks for
// the model picker. Long names are elided; the tooltip keeps them whole.
class ModelChip : public Button {
    Q_OBJECT
public:
    explicit ModelChip(AppState *state, QWidget *parent = nullptr);
    QString displayText() const { return m_display; }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }
    // The menu a click opens in the current state, or null when a click asks for the picker.
    QMenu *menuForState();

    // The engine chosen for the next load; its entry in the Engine menu is checked.
    void setEngine(const QString &engine);

signals:
    void pickRequested();
    void unloadRequested();
    void adapterRequested();                       // choose the loaded model's adapter
    void engineRequested(const QString &engine);   // "", "vllm", "llamacpp", "torch", "ollama"

protected:
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void sync();
    void applyText();
    QPixmap dotPixmap() const;
    AppState *m_state;
    BusyDots *m_dots;
    QLabel *m_dot;
    QLabel *m_name;
    QLabel *m_engine;
    QLabel *m_chevron;
    QString m_nameText, m_engineText;
    QMenu *m_menu = nullptr;
    QMenu *m_engines = nullptr;
    QString m_chosenEngine;
    QString m_display;
};
