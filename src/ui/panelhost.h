#pragma once
// A panel that sits below the charts with a small title bar. Dragging the bar (or pressing the
// float button) tears the panel out into a semi-transparent floating window; pressing the button
// again docks it back into its original place.
#include <QPoint>
#include <QWidget>

class QLabel;
class QToolButton;
class QVBoxLayout;
class QSlider;
class QSizeGrip;

class PanelHost : public QWidget {
    Q_OBJECT
public:
    PanelHost(const QString &title, QWidget *content, QWidget *parent = nullptr);

    void setTitle(const QString &title);
    void setClosable(bool on);
    // Fill/restore button (the reference implementation readout boxes): the owner expands this panel over the whole
    // readout area and calls setExpanded() to flip the arrow. Hidden while the panel floats.
    void setExpandable(bool on);
    void setExpanded(bool on);
    bool isExpanded() const { return m_expanded; }
    // Surface colours for a plain-text readout (the analysis box uses the chart background, so it
    // matches the plot area instead of the window surface). The log view keeps its own theme rule.
    void setTextSurface(const QColor &base, const QColor &text);
    // Widget whose geometry is used to place the panel the first time it is torn out
    // (the chart area). The first float is half as wide as it, at its bottom-left corner.
    void setReferenceWidget(QWidget *w);
    bool isFloating() const { return m_floating; }
    void setFloating(bool on);
    // Rebuild the panel's own rules after a light/dark switch (a torn-out panel is a top
    // level window and keeps its own style sheet).
    void refreshTheme();

    // Torn-out panels are part of the saved session: last position, width and the background
    // transparency, plus a way to put them back before the first float.
    QPoint floatPosition() const { return m_floatPos; }
    int floatWidth() const { return m_floatSize.width(); }
    int transparency() const;
    void setTransparency(int percent);
    void restoreFloatGeometry(const QPoint &pos, int width);

signals:
    void closed();
    void floatingChanged(bool on);
    void expandRequested();   // the ↗ button; the owner decides what "fill" means

protected:
    bool eventFilter(QObject *o, QEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void moveEvent(QMoveEvent *e) override;
    void paintEvent(QPaintEvent *e) override;

private:
    void applyStyle();

    QLabel *m_title = nullptr;
    QWidget *m_bar = nullptr;
    QWidget *m_content = nullptr;
    QToolButton *m_floatBtn = nullptr;
    QToolButton *m_closeBtn = nullptr;
    QToolButton *m_expandBtn = nullptr;  // ↗ fill the readout area / ↙ restore the split
    bool m_expanded = false;
    bool m_expandable = false;
    QColor m_surfaceBase;   // content background requested by the owner (invalid = theme default)
    QColor m_surfaceText;
    QSlider *m_transSlider = nullptr;  // background transparency slider (0-90 %)
    QLabel *m_transLabel = nullptr;    // "透明" caption left of the slider
    QSizeGrip *m_grip = nullptr;       // resize corner shown while floating
    QVBoxLayout *m_layout = nullptr;
    QWidget *m_homeParent = nullptr;
    QWidget *m_reference = nullptr;   // chart area, used for the first float geometry
    QSize m_floatSize;                // last floating size (restored on the next float)
    QPoint m_floatPos;                // last floating position
    int m_dockedMinHeight = 0;         // minimum height while docked (restored on dock)
    bool m_hasFloatGeometry = false;
    QVBoxLayout *m_homeLayout = nullptr;
    int m_homeIndex = -1;
    bool m_floating = false;
    bool m_dragging = false;
    QPoint m_dragStart;
    QPoint m_dragOrigin;
};
