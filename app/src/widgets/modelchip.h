#pragma once
#include "widgets/button.h"

class AppState;
class BusyDots;
class QMenu;

// The title bar's model chip: the one place that shows, and changes, the model the app talks to.
// "No model loaded" · "Loading <name>…" (busy dots) · "<name> · <engine>[ · <adapter>]" · "Load failed".
// Loaded: a menu to switch model, change adapter or engine, or unload; otherwise a click asks for
// the model picker. Long names are elided; the tooltip keeps them whole.
class ModelChip : public Button {
    Q_OBJECT
public:
    explicit ModelChip(AppState *state, QWidget *parent = nullptr);
    QString displayText() const { return m_display; }
    // The menu a click opens in the current state, or null when a click asks for the picker.
    QMenu *menuForState();

signals:
    void pickRequested();
    void unloadRequested();
    void adapterRequested();
    void engineRequested(const QString &engine);   // "", "vllm", "llamacpp", "torch", "ollama"

protected:
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void sync();
    void applyText();
    QIcon dotIcon() const;
    AppState *m_state;
    BusyDots *m_dots;
    QMenu *m_menu = nullptr;
    QString m_display;
};
