#pragma once
// A collapsible section: a left-aligned header button (▸/▾) that toggles a
// content area, used for the grouped settings panel on the right.
#include <QWidget>

class QPushButton;
class QVBoxLayout;

class CollapsibleSection : public QWidget {
    Q_OBJECT
public:
    explicit CollapsibleSection(const QString &title, bool expanded = true, QWidget *parent = nullptr);

    QVBoxLayout *contentLayout() const { return m_contentLayout; }
    bool isExpanded() const { return m_expanded; }
    void setExpanded(bool on);

private:
    void updateArrow();

    QString m_title;
    QPushButton *m_header = nullptr;
    QWidget *m_content = nullptr;
    QVBoxLayout *m_contentLayout = nullptr;
    bool m_expanded = true;
};
