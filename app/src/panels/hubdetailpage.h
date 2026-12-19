#pragma once

#include <QLabel>
#include <QWidget>

class QHBoxLayout;
class QPushButton;
class QVBoxLayout;
class TabWidget;

// One line of text that elides with … to its width and keeps the whole text in its tooltip.
class HubElideLabel : public QLabel {
public:
    explicit HubElideLabel(const QString &objectName, QWidget *parent = nullptr);
    void setFullText(const QString &text);
    QString fullText() const { return m_full; }
    // Shown while the text fits (for example the full repository id); elided text shows the whole text.
    void setFitTip(const QString &tip) { m_fitTip = tip; refit(); }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void refit();
    QString m_full;
    QString m_fitTip;
};

// The page Discover opens for a model or a dataset: Back and the page's actions on one row, the
// name (with a badge beside it) and a one-line summary under it, an optional band for progress or
// notes, then tabs. Each tab's page only claims height while shown, so the hub's scroll area ends
// where the open tab ends.
class HubDetailPage : public QWidget {
public:
    HubDetailPage(const QString &backText, QWidget *parent = nullptr);
    QPushButton *backButton() const { return m_back; }
    void addAction(QWidget *action);           // right-aligned beside Back, in call order
    void setTitle(const QString &title, const QString &tooltip = {});
    void addBadge(QWidget *badge);             // beside the title
    void setMeta(const QString &line);
    QVBoxLayout *band() const { return m_band; }   // between the heading and the tabs
    TabWidget *tabs() const { return m_tabs; }
    void clearTabs() { m_tabs = nullptr; }      // after the caller deleted them (a page with a note only)
    QVBoxLayout *addTab(const QString &name);  // a new tab's layout (18px top margin)

private:
    QPushButton *m_back = nullptr;
    QHBoxLayout *m_actions = nullptr;
    HubElideLabel *m_title = nullptr;
    QHBoxLayout *m_titleRow = nullptr;
    HubElideLabel *m_meta = nullptr;
    QVBoxLayout *m_band = nullptr;
    TabWidget *m_tabs = nullptr;
};
