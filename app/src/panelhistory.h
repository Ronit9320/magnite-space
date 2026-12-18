#pragma once
#include <QList>

// The panels visited, for the title bar's Back and Forward. Visiting a panel drops anything ahead
// of the current place; repeats in a row collapse; the oldest places fall off past 50.
class PanelHistory {
public:
    static constexpr int kLimit = 50;

    void visit(int panel) {
        if (m_at >= 0 && m_places[m_at] == panel) return;
        m_places.erase(m_places.begin() + (m_at + 1), m_places.end());
        m_places.append(panel);
        if (m_places.size() > kLimit) m_places.removeFirst();
        m_at = m_places.size() - 1;
    }
    bool canGoBack() const { return m_at > 0; }
    bool canGoForward() const { return m_at >= 0 && m_at < m_places.size() - 1; }
    int goBack() { if (canGoBack()) --m_at; return current(); }
    int goForward() { if (canGoForward()) ++m_at; return current(); }
    int current() const { return m_at >= 0 ? m_places[m_at] : -1; }

private:
    QList<int> m_places;
    int m_at = -1;
};
