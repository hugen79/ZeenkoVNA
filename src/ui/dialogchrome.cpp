#include "dialogchrome.h"
#include "theme.h"
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QSizeGrip>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

namespace {

// Edge line, painted by an overlay child because the app style sheet paints a background on every
// widget (a plain border on the dialog would be hidden by the contents).
class FrameOverlay : public QWidget {
public:
    explicit FrameOverlay(QWidget *parent, int width = 1) : QWidget(parent), m_width(width)
    {
        setObjectName(QStringLiteral("windowFrame"));
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAutoFillBackground(false);
        setFocusPolicy(Qt::NoFocus);
        setStyleSheet(QStringLiteral("background: transparent; border: none;"));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setPen(QPen(themeColors().windowBorder, m_width));
        const int w = width(), h = height();
        if (w < 2 || h < 2)
            return;
        const int w1 = w - 1, h1 = h - 1;
        for (int i = 0; i < m_width; ++i) {
            p.drawLine(i, i, w1 - i, i);
            p.drawLine(i, h1 - i, w1 - i, h1 - i);
            p.drawLine(i, i, i, h1 - i);
            p.drawLine(w1 - i, i, w1 - i, h1 - i);
        }
    }

private:
    int m_width = 1;
};

// Title bar: drag to move, close button on the right.
class TitleBar : public QWidget {
public:
    explicit TitleBar(QDialog *dlg) : QWidget(dlg), m_dlg(dlg)
    {
        setObjectName(QStringLiteral("panelTitleBar"));
        setFixedHeight(26);
        auto *h = new QHBoxLayout(this);
        h->setContentsMargins(8, 0, 4, 0);
        h->setSpacing(4);
        auto *label = new QLabel(dlg->windowTitle(), this);
        label->setObjectName(QStringLiteral("panelTitleBar"));
        h->addWidget(label, 1);
        auto *close = new QToolButton(this);
        close->setObjectName(QStringLiteral("panelTitleClose"));
        close->setText(QStringLiteral("\u2715"));
        close->setToolTip(QStringLiteral("Close"));
        h->addWidget(close);
        QObject::connect(close, &QToolButton::clicked, dlg, &QDialog::close);
    }

protected:
    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton)
            m_off = e->globalPosition().toPoint() - m_dlg->frameGeometry().topLeft();
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (e->buttons() & Qt::LeftButton)
            m_dlg->move(e->globalPosition().toPoint() - m_off);
    }

private:
    QDialog *m_dlg = nullptr;
    QPoint m_off;
};

// Keeps the overlay and the size grip in step with the dialog.
class ChromeWatch : public QObject {
public:
    explicit ChromeWatch(QObject *parent) : QObject(parent) {}
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (e->type() == QEvent::Resize) {
            if (auto *w = qobject_cast<QWidget *>(o)) {
                if (auto *frame = w->findChild<QWidget *>(QStringLiteral("windowFrame")))
                    frame->setGeometry(w->rect());
                for (QSizeGrip *grip : w->findChildren<QSizeGrip *>())
                    grip->move(w->width() - grip->width() - 1, w->height() - grip->height() - 1);
            }
        }
        return QObject::eventFilter(o, e);
    }
};

} // namespace

void installDialogChrome(QDialog *dlg)
{
    if (!dlg)
        return;
    dlg->setWindowFlag(Qt::FramelessWindowHint, true);
    dlg->setProperty("vnaChrome", true);   // applyThemeStyleSheet() keeps it in step with the app

    // Insert the title bar into the dialog's own vertical layout instead of replacing the layout:
    // QWidget::setLayout() refuses to replace an existing layout, and a "wrapper" layout leaves the
    // content at y=0 - which is exactly the overlap this used to show.
    auto *box = qobject_cast<QVBoxLayout *>(dlg->layout());
    if (!box) {
        // No vertical layout to extend: add one with the bar on top and let the old layout follow.
        auto *root = new QVBoxLayout(dlg);
        root->setContentsMargins(1, 0, 1, 1);
        root->setSpacing(0);
        root->addWidget(new TitleBar(dlg));
    } else {
        box->insertWidget(0, new TitleBar(dlg));
        box->setContentsMargins(box->contentsMargins().left(), 0, box->contentsMargins().right(), 0);
        box->setSpacing(0);
    }

    auto *frame = new FrameOverlay(dlg, 2);
    frame->setGeometry(dlg->rect());
    frame->raise();
    auto *grip = new QSizeGrip(dlg);
    grip->resize(16, 16);
    grip->raise();
    auto *watch = new ChromeWatch(dlg);
    dlg->installEventFilter(watch);
}
