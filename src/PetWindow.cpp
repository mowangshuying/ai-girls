#include "PetWindow.h"

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QTimer>

#include <algorithm>
#include <cmath>

PetWindow::PetWindow(const SpriteSheet& sheet, qreal displayScale, QWidget* parent)
    : QWidget(parent), sheet_(sheet), displayScale_(std::clamp(displayScale, 0.05, 2.0))
{
    // A desktop pet has no title bar, stays above normal windows and does not
    // claim a task bar entry (Qt::Tool).
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    // Only the character pixels are opaque; the rest of the window must stay clear.
    setAttribute(Qt::WA_TranslucentBackground);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::OpenHandCursor);
    setWindowTitle(sheet_.action().id);

    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);
    connect(timer_, &QTimer::timeout, this, &PetWindow::onTick);

    resize(displaySize());
    if (sheet_.frameCount() > 1) {
        timer_->start(qMax(1, 1000 / qMax(1, sheet_.action().fps)));
    }
}

void PetWindow::setSheet(const SpriteSheet& sheet)
{
    sheet_ = sheet;
    frame_ = 0;
    setWindowTitle(sheet_.action().id);
    resize(displaySize());
    timer_->setInterval(qMax(1, 1000 / qMax(1, sheet_.action().fps)));
    update();
}

void PetWindow::setDisplayScale(qreal displayScale)
{
    displayScale_ = std::clamp(displayScale, 0.05, 2.0);
    // Keep the feet in place: grow/shrink around the bottom edge.
    const QPoint bottom = mapToGlobal(QPoint(width() / 2, height()));
    resize(displaySize());
    move(bottom.x() - width() / 2, bottom.y() - height());
    update();
}

QSize PetWindow::displaySize() const
{
    const PetAction& action = sheet_.action();
    return QSize(std::max(1, int(std::lround(action.frameWidth * displayScale_))),
                 std::max(1, int(std::lround(action.frameHeight * displayScale_))));
}

void PetWindow::onTick()
{
    const int count = sheet_.frameCount();
    if (count <= 0) {
        return;
    }
    frame_ = (frame_ + 1) % count;
    update();
}

void PetWindow::setPlaying(bool playing)
{
    playing_ = playing;
    if (playing_ && sheet_.frameCount() > 1) {
        timer_->start();
    } else {
        timer_->stop();
    }
}

void PetWindow::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter(this);
    sheet_.paintFrame(&painter, rect(), frame_);
}

void PetWindow::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        dragging_ = true;
        dragOffset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void PetWindow::mouseMoveEvent(QMouseEvent* event)
{
    if (dragging_ && (event->buttons() & Qt::LeftButton)) {
        move(event->globalPosition().toPoint() - dragOffset_);
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void PetWindow::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        dragging_ = false;
        setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void PetWindow::contextMenuEvent(QContextMenuEvent* event)
{
    QMenu menu(this);

    QAction* toggle = menu.addAction(playing_ ? QStringLiteral("暂停动画") : QStringLiteral("继续动画"));
    connect(toggle, &QAction::triggered, this, [this] { setPlaying(!playing_); });

    QMenu* sizes = menu.addMenu(QStringLiteral("大小"));
    const qreal scales[] = {0.20, 0.26, 0.32, 0.42, 0.55};
    for (qreal scale : scales) {
        QAction* item = sizes->addAction(QStringLiteral("%1%").arg(int(qRound(scale * 100.0))));
        item->setCheckable(true);
        item->setChecked(qFuzzyCompare(scale, displayScale_));
        connect(item, &QAction::triggered, this, [this, scale] { setDisplayScale(scale); });
    }

    menu.addSeparator();
    QAction* quit = menu.addAction(QStringLiteral("退出"));
    connect(quit, &QAction::triggered, qApp, &QApplication::quit);

    // QContextMenuEvent is not a QSinglePointEvent: map its widget-local
    // position to global coordinates instead.
    menu.exec(mapToGlobal(event->pos()));
}

void PetWindow::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        close();
        return;
    }
    if (event->key() == Qt::Key_Space) {
        setPlaying(!playing_);
        return;
    }
    QWidget::keyPressEvent(event);
}
