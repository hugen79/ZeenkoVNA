#include "panelhost.h"
#include "theme.h"
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPlainTextEdit>
#include <QResizeEvent>
#include <QSizeGrip>
#include <QSlider>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <cstdlib>

PanelHost::PanelHost(const QString &title, QWidget *content, QWidget *parent) : QWidget(parent), m_content(content)
{
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);

    m_bar = new QWidget(this);
    m_bar->setObjectName(QStringLiteral("panelBar"));
    m_bar->setFixedHeight(22);
    m_bar->setCursor(Qt::OpenHandCursor);
    auto *h = new QHBoxLayout(m_bar);
    h->setContentsMargins(6, 0, 4, 0);
    h->setSpacing(4);
    m_title = new QLabel(title, m_bar);
    m_title->setObjectName(QStringLiteral("panelBarTitle"));
    h->addWidget(m_title, 1);

    // Transparency label + slider (only meaningful while floating).
    m_transLabel = new QLabel(QStringLiteral("Transparency"), m_bar);
    m_transLabel->setObjectName(QStringLiteral("panelBarLabel"));
    m_transLabel->setCursor(Qt::ArrowCursor);
    m_transLabel->hide();
    h->addWidget(m_transLabel);

    m_transSlider = new QSlider(Qt::Horizontal, m_bar);
    m_transSlider->setObjectName(QStringLiteral("panelBarSlider"));
    m_transSlider->setRange(0, 90);
    m_transSlider->setSingleStep(5);
    m_transSlider->setPageStep(10);
    m_transSlider->setValue(80);
    m_transSlider->setFixedWidth(86);
    m_transSlider->setToolTip(QStringLiteral("Background transparency of the floating panel"));
    m_transSlider->setCursor(Qt::ArrowCursor);
    m_transSlider->hide();
    h->addWidget(m_transSlider);

    m_closeBtn = new QToolButton(m_bar);
    m_closeBtn->setObjectName(QStringLiteral("panelBarBtn"));
    m_closeBtn->setText(QStringLiteral("✕"));
    m_closeBtn->setToolTip(QStringLiteral("Hide this panel"));
    m_closeBtn->setCursor(Qt::ArrowCursor);
    m_closeBtn->hide();
    h->addWidget(m_closeBtn);

    // Fill/restore button. The glyph is the chart's own "Fill chart area" symbol (▣, see
    // ChartPane::buildToolStrip), so both areas offer the same control for the same action.
    m_expandBtn = new QToolButton(m_bar);
    m_expandBtn->setObjectName(QStringLiteral("panelBarBtn"));
    m_expandBtn->setText(QStringLiteral("▣"));
    m_expandBtn->setToolTip(QStringLiteral("Fill the readout area"));
    m_expandBtn->setCursor(Qt::ArrowCursor);
    m_expandBtn->hide();
    h->addWidget(m_expandBtn);

    // Float/dock button, kept at the far right of the title bar.
    m_floatBtn = new QToolButton(m_bar);
    m_floatBtn->setObjectName(QStringLiteral("panelBarBtn"));
    m_floatBtn->setText(QStringLiteral("⧉"));
    m_floatBtn->setToolTip(QStringLiteral("Float this panel (drag the title bar too)"));
    m_floatBtn->setCursor(Qt::ArrowCursor);
    h->addWidget(m_floatBtn);

    // Bottom-right size grip so the floating window can be resized by dragging its corner.
    m_grip = new QSizeGrip(this);
    m_grip->setObjectName(QStringLiteral("panelGrip"));
    m_grip->setToolTip(QStringLiteral("Drag to resize"));
    m_grip->resize(14, 14);
    m_grip->hide();

    m_layout->addWidget(m_bar);
    if (m_content) {
        m_content->setParent(this);
        m_layout->addWidget(m_content, 1);
    }
    m_bar->installEventFilter(this);
    m_title->installEventFilter(this);

    connect(m_floatBtn, &QToolButton::clicked, this, [this] { setFloating(!m_floating); });
    connect(m_transSlider, &QSlider::valueChanged, this, [this](int) {
        if (m_floating)
            applyStyle();  // only the background alpha changes, the text stays opaque
    });
    connect(m_closeBtn, &QToolButton::clicked, this, [this] {
        hide();
        emit closed();
    });
    connect(m_expandBtn, &QToolButton::clicked, this, [this] { emit expandRequested(); });
    applyStyle();
}

void PanelHost::setTitle(const QString &title)
{
    if (m_title)
        m_title->setText(title);
}

void PanelHost::setClosable(bool on)
{
    if (m_closeBtn)
        m_closeBtn->setVisible(on);
}

void PanelHost::setExpandable(bool on)
{
    m_expandable = on;
    if (!m_expandBtn)
        return;
    m_expandBtn->setVisible(on && !m_floating);
}

void PanelHost::setTextSurface(const QColor &base, const QColor &text)
{
    m_surfaceBase = base;
    m_surfaceText = text;
    applyStyle();
}

void PanelHost::setExpanded(bool on)
{
    m_expanded = on;
    if (!m_expandBtn)
        return;
    // The glyph stays the chart's ⛶; the tooltip says what the next click does.
    m_expandBtn->setToolTip(on ? QStringLiteral("Restore the readout split")
                               : QStringLiteral("Fill the readout area"));
}

void PanelHost::setReferenceWidget(QWidget *w)
{
    m_reference = w;
}

void PanelHost::applyStyle()
{
    // While floating the panel is translucent. The application stylesheet paints every QWidget
    // (and the QTableWidget viewport) with an opaque colour, so the floating state overrides
    // those rules explicitly, and the backed widgets stop filling their own background.
    for (QTableWidget *t : findChildren<QTableWidget *>()) {
        t->setAutoFillBackground(!m_floating);
        if (t->viewport()) {
            t->viewport()->setAutoFillBackground(!m_floating);
            QPalette pal = t->viewport()->palette();
            pal.setColor(QPalette::Window, m_floating ? QColor(Qt::transparent) : themeColors().windowBg);
            pal.setColor(QPalette::Base, m_floating ? QColor(Qt::transparent) : themeColors().windowBg);
            t->viewport()->setPalette(pal);
        }
        // The column titles live in a QHeaderView, which is a scroll area of its own: the global
        // `QHeaderView::section { background-color: @panelBg@; }` rule (white in the light theme)
        // kept winning over the panel's own transparent rule, so the header row stayed solid while
        // every other row was see-through. Give the header its own style sheet + palette while
        // floating, and restore both when docking back.
        for (QHeaderView *hv : {t->horizontalHeader(), t->verticalHeader()}) {
            if (!hv)
                continue;
            hv->setAutoFillBackground(!m_floating);
            hv->viewport()->setAutoFillBackground(!m_floating);
            QPalette hp = hv->viewport()->palette();
            hp.setColor(QPalette::Window, m_floating ? QColor(Qt::transparent) : themeColors().windowBg);
            hp.setColor(QPalette::Base, m_floating ? QColor(Qt::transparent) : themeColors().windowBg);
            hp.setColor(QPalette::Button, m_floating ? QColor(Qt::transparent) : themeColors().panelBg);
            hv->setPalette(hp);
            hv->viewport()->setPalette(hp);
            hv->setStyleSheet(m_floating
                                  ? QStringLiteral("QHeaderView { background: transparent; }"
                                                   "QHeaderView::section { background: transparent;"
                                                   " color: %1; border: none; }")
                                        .arg(themeColors().text.name())
                                  : QString());
        }
    }
    if (auto *pe = findChild<QPlainTextEdit *>()) {
        // The theme paints QWidget backgrounds, so a palette alone cannot win over the style sheet.
        // Docked views keep their own rule (#logView for the log, #measureView for the analysis box,
        // which uses the chart canvas colour); a floating panel switches them to transparent text.
        pe->setAutoFillBackground(!m_floating);
        if (m_floating) {
            const QColor text = m_surfaceText.isValid() ? m_surfaceText : themeColors().text;
            pe->setStyleSheet(QStringLiteral("QPlainTextEdit { background: transparent; border: none;"
                                             " color: %1; }")
                                  .arg(text.name()));
        } else {
            pe->setStyleSheet(QString());
        }
        if (pe->viewport()) {
            pe->viewport()->setAutoFillBackground(!m_floating);
            // The application sheet paints every QWidget (including this scroll viewport) with the
            // window colour, so the viewport needs its own rule to show the chart surface instead.
            if (m_floating)
                pe->viewport()->setStyleSheet(QStringLiteral("background: transparent;"));
            else if (m_surfaceBase.isValid())
                pe->viewport()->setStyleSheet(
                    QStringLiteral("background-color: %1;").arg(m_surfaceBase.name()));
            else
                pe->viewport()->setStyleSheet(QString());
        }
    }
    if (!m_floating) {
        setStyleSheet(QString());
        return;
    }
    // Only the panel background is translucent; the text stays solid and every other surface (table
    // rows, the column titles, the title bar) is painted transparent so the chart shows through the
    // whole panel. The translucent background itself is painted in paintEvent() (a stylesheet rule
    // can be dropped by a parse error, which made the transparency silently disappear).
    // The floating window is a top level widget, so the application sheet does not reliably reach
    // it - build the rules from the current theme instead of a hard-coded dark palette.
    const ThemeColors &c = themeColors();
    QColor accentSoft = c.accent;
    accentSoft.setAlpha(200);
    QColor selection = c.accent;
    selection.setAlpha(210);
    setStyleSheet(QStringLiteral(
                      "PanelHost { background: transparent; border: none; }"
                      "#panelBar { background: transparent; }"
                      "#panelBarTitle { color: %1; font-weight: bold; background: transparent; }"
                      "#panelBarLabel { color: %2; background: transparent; }"
                      "#panelBarBtn { background: transparent; border: 1px solid %4;"
                      " border-radius: 3px; color: %2; padding: 0px 4px; }"
                      "#panelBarBtn:hover { color: %1; }"
                      "#panelBarSlider { background: transparent; }"
                      "#panelBarSlider::groove:horizontal { height: 4px; background: rgba(150, 150, 165, 160); border-radius: 2px; }"
                      "#panelBarSlider::handle:horizontal { width: 10px; margin: -4px 0; border-radius: 5px; background: %3; }"
                      "#panelBarSlider::sub-page:horizontal { background: %4; border-radius: 2px; }"
                      "#panelGrip { background: transparent; }"
                      "QTableWidget { background: transparent; border: none; }"
                      "QTableWidget QWidget { background: transparent; }"
                      "QTableWidget::item { background: transparent; }"
                      "QTableWidget::item:selected { background: %5; }"
                      // The column titles used to paint a nearly opaque band (alpha 220) that stood
                      // out against the translucent panel; keep them as transparent as the rows.
                      "QHeaderView { background: transparent; }"
                      "QHeaderView::section { background: transparent; color: %2; border: none; }"
                      "QTableCornerButton::section { background: transparent; }"
                      "QPlainTextEdit { background: transparent; color: %2; border: none; }")
                      .arg(c.textBright.name(), c.text.name(), c.accent.name(),
                           accentSoft.name(QColor::HexArgb), selection.name(QColor::HexArgb)));
    update();
}

// Paints the semi-transparent rounded background of the floating panel.
void PanelHost::paintEvent(QPaintEvent *e)
{
    QWidget::paintEvent(e);
    if (!m_floating)
        return;
    const int trans = m_transSlider ? m_transSlider->value() : 80;   // transparency in percent
    const int alpha = qRound(255.0 * (100 - trans) / 100.0);          // 80 % -> 51
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor edge = themeColors().windowBorder;
    edge.setAlpha(qMin(255, alpha + 90));
    QColor fill = themeColors().windowBg;
    fill.setAlpha(alpha);
    p.setPen(QPen(edge, 1));
    p.setBrush(fill);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
}

void PanelHost::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    if (m_grip)
        m_grip->move(width() - m_grip->width() - 2, height() - m_grip->height() - 2);
    if (m_grip && m_floating)
        m_grip->raise();
    if (m_floating)
        m_floatSize = size();  // remember the size the user dragged (restored on the next float)
}

void PanelHost::moveEvent(QMoveEvent *e)
{
    QWidget::moveEvent(e);
    if (m_floating)
        m_floatPos = pos();
}

int PanelHost::transparency() const
{
    return m_transSlider ? m_transSlider->value() : 80;
}

void PanelHost::setTransparency(int percent)
{
    if (m_transSlider && m_transSlider->value() != percent)
        m_transSlider->setValue(percent);
}

// Remember the geometry the panel had when it was last torn out and, if it is floating right now,
// apply it (the height always follows the content, only the width is user controlled).
void PanelHost::restoreFloatGeometry(const QPoint &pos, int width)
{
    m_floatPos = pos;
    m_hasFloatGeometry = true;
    if (width > 0)
        m_floatSize = QSize(qMax(200, width), m_floatSize.height());
    if (m_floating) {
        resize(m_floatSize.width(), height());
        move(m_floatPos);
    }
}

void PanelHost::refreshTheme()
{
    applyStyle();
    update();
}

void PanelHost::setFloating(bool on)
{
    if (on == m_floating)
        return;
    // Set the flag first: applyStyle() below needs to know that the panel is now floating,
    // otherwise the first tear-out kept the docked (opaque) look.
    m_floating = on;
    if (on) {
        m_homeParent = parentWidget();
        m_homeLayout = qobject_cast<QVBoxLayout *>(m_homeParent ? m_homeParent->layout() : nullptr);
        m_homeIndex = m_homeLayout ? m_homeLayout->indexOf(this) : -1;
        const QSize keep = size();
        // Detach from the layout completely (setParent(nullptr)) - setting the home parent again
        // left the widget in that parent's layout, so it never really floated (no transparency,
        // no size grip). Qt::WindowStaysOnTopHint keeps it above the main window instead.
        setParent(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        setAttribute(Qt::WA_TranslucentBackground, true);
        // The height is always the minimum the content needs; only the width is adjustable.
        m_dockedMinHeight = minimumHeight();
        const int minW = qMax(360, minimumSizeHint().width());
        const int minH = qMax(90, minimumSizeHint().height());
        setFixedHeight(minH);
        int w = m_hasFloatGeometry ? m_floatSize.width() : 0;
        if (w <= 0) {
            // First float: half the width of the chart area (but not below the usable minimum),
            // anchored at the bottom-left corner of the chart area.
            const QWidget *ref = m_reference ? m_reference : m_homeParent;
            const int refW = ref ? ref->width() : 800;
            const int refH = ref ? ref->height() : 600;
            w = qMax(minW, refW / 2);
            if (ref) {
                const QPoint origin = ref->mapToGlobal(QPoint(0, 0));
                m_floatPos = QPoint(origin.x() + 10, origin.y() + refH - minH - 10);
            }
            m_hasFloatGeometry = true;
        }
        m_floatSize = QSize(w, minH);
        resize(w, minH);
        m_floatBtn->setToolTip(QStringLiteral("Dock this panel back below the charts"));
        // Identify the torn-out window by its panel name (the OS title is not drawn, but the
        // task bar and Alt+Tab use it).
        setWindowTitle(m_title ? m_title->text() : QString());
        if (m_transLabel)
            m_transLabel->show();
        if (m_transSlider)
            m_transSlider->show();
        if (m_expandBtn)
            m_expandBtn->hide();  // "fill" only applies while the panel sits in the readout area
        applyStyle();
        // Only the background is transparent: the window itself stays fully opaque so the
        // text, headers and rows remain solid.
        setWindowOpacity(1.0);
        if (m_grip) {
            m_grip->move(width() - m_grip->width() - 2, height() - m_grip->height() - 2);
            m_grip->show();
            m_grip->raise();
        }
        move(m_floatPos);
        show();
        raise();
    } else {
        hide();
        if (m_transLabel)
            m_transLabel->hide();
        if (m_transSlider)
            m_transSlider->hide();
        if (m_grip)
            m_grip->hide();
        // Unlock the height again: the docked panel is sized by its splitter.
        setMaximumHeight(QWIDGETSIZE_MAX);
        if (m_dockedMinHeight > 0)
            setMinimumHeight(m_dockedMinHeight);
        setWindowOpacity(1.0);
        setWindowFlags(Qt::Widget);
        setAttribute(Qt::WA_TranslucentBackground, false);
        if (m_homeParent)
            setParent(m_homeParent);
        applyStyle();
        if (m_homeLayout) {
            if (m_homeIndex >= 0 && m_homeIndex <= m_homeLayout->count())
                m_homeLayout->insertWidget(m_homeIndex, this);
            else
                m_homeLayout->addWidget(this);
        }
        m_floatBtn->setToolTip(QStringLiteral("Float this panel (drag the title bar too)"));
        if (m_expandBtn && m_expandBtn->isVisibleTo(this) == false && m_expandable)
            m_expandBtn->show();
        show();
    }
    emit floatingChanged(on);
}

bool PanelHost::eventFilter(QObject *o, QEvent *e)
{
    if (o == m_bar || o == m_title) {
        switch (e->type()) {
        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(e);
            if (me->button() == Qt::LeftButton) {
                m_dragging = true;
                m_dragStart = me->globalPosition().toPoint();
                m_dragOrigin = m_floating ? pos() : mapToGlobal(QPoint(0, 0));
                m_bar->setCursor(Qt::ClosedHandCursor);
                return true;
            }
            break;
        }
        case QEvent::MouseMove: {
            if (!m_dragging)
                break;
            auto *me = static_cast<QMouseEvent *>(e);
            const QPoint g = me->globalPosition().toPoint();
            const QPoint d = g - m_dragStart;
            if (!m_floating && (std::abs(d.x()) > 24 || std::abs(d.y()) > 24)) {
                // Tear the panel out and put it under the cursor.
                setFloating(true);
                move(g - QPoint(width() / 2, 11));
                m_dragStart = g;
                return true;
            }
            if (m_floating)
                move(m_dragOrigin + d);
            return true;
        }
        case QEvent::MouseButtonRelease:
            if (m_dragging) {
                m_dragging = false;
                m_bar->setCursor(Qt::OpenHandCursor);
                return true;
            }
            break;
        case QEvent::MouseButtonDblClick:
            setFloating(!m_floating);
            return true;
        default:
            break;
        }
    }
    return QWidget::eventFilter(o, e);
}
