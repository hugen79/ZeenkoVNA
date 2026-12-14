#include "collapsiblesection.h"
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

CollapsibleSection::CollapsibleSection(const QString &title, bool expanded, QWidget *parent)
    : QWidget(parent), m_title(title), m_expanded(expanded)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_header = new QPushButton(this);
    m_header->setCheckable(true);
    m_header->setChecked(expanded);
    m_header->setObjectName(QStringLiteral("sectionHeader"));
    m_header->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    updateArrow();
    connect(m_header, &QPushButton::toggled, this, [this](bool on) {
        m_expanded = on;
        m_content->setVisible(on);
        updateArrow();
    });
    root->addWidget(m_header);

    m_content = new QWidget(this);
    m_content->setObjectName(QStringLiteral("sectionContent"));
    m_content->setVisible(expanded);
    m_contentLayout = new QVBoxLayout(m_content);
    m_contentLayout->setContentsMargins(6, 2, 6, 6);
    m_contentLayout->setSpacing(4);
    root->addWidget(m_content);
}

void CollapsibleSection::setExpanded(bool on)
{
    m_expanded = on;
    m_content->setVisible(on);
    updateArrow();
    QSignalBlocker b(m_header);
    m_header->setChecked(on);
}

void CollapsibleSection::updateArrow()
{
    m_header->setText((m_expanded ? QStringLiteral("\u25BE ") : QStringLiteral("\u25B8 ")) + m_title);
}
