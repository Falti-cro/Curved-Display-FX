#include "pinfx-preview-overlay.hpp"

#include <obs-module.h>

#include <QApplication>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QRegion>
#include <QWidget>
#include <algorithm>
#include <array>

namespace {
constexpr int kHandleRadius = 6;
constexpr int kHitRadius = 18;
constexpr int kScanIntervalMs = 500;

QString pointText(const QPointF &p)
{
    return QStringLiteral("(%1, %2)").arg(p.x(), 0, 'f', 3).arg(p.y(), 0, 'f', 3);
}
}

class PinFXOverlayWidget final : public QWidget {
public:
    explicit PinFXOverlayWidget(QWidget *parent)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("PinFXCornerOverlay"));
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_NoSystemBackground);
        setMouseTracking(true);

        points = {QPointF(0.0, 0.0), QPointF(1.0, 0.0),
                  QPointF(1.0, 1.0), QPointF(0.0, 1.0)};
        updateHitMask();
        blog(LOG_INFO, "[3d-pinfx] Overlay widget created; parent=%p size=%dx%d",
             static_cast<void *>(parent), width(), height());
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        updateHitMask();
        blog(LOG_INFO, "[3d-pinfx] Preview overlay resized: %dx%d",
             width(), height());
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPen linePen(QColor(255, 235, 0, 245), 2.0);
        painter.setPen(linePen);
        for (int i = 0; i < 4; ++i)
            painter.drawLine(pointPixel(i), pointPixel((i + 1) % 4));

        for (int i = 0; i < 4; ++i) {
            const QPoint p = pointPixel(i);
            painter.setPen(QPen(QColor(40, 35, 0), 2));
            painter.setBrush(QColor(255, 235, 0, 255));
            painter.drawEllipse(p, kHandleRadius, kHandleRadius);
            painter.setPen(QColor(40, 35, 0));
            painter.drawText(QRect(p.x() - 15, p.y() - 31, 30, 20),
                             Qt::AlignCenter, QString::number(i + 1));
        }
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) {
            event->ignore();
            return;
        }
        activePoint = hitTest(event->position().toPoint());
        if (activePoint < 0) {
            event->ignore();
            return;
        }
        dragging = true;
        blog(LOG_INFO, "[3d-pinfx] Corner %d drag start at %s",
             activePoint + 1, qPrintable(pointText(points[activePoint])));
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!dragging || activePoint < 0)
            return;

        const QPoint p = event->position().toPoint();
        points[activePoint] = QPointF(
            std::clamp(double(p.x()) / std::max(1, width()), 0.0, 1.0),
            std::clamp(double(p.y()) / std::max(1, height()), 0.0, 1.0));
        updateHitMask();
        update();
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (!dragging || event->button() != Qt::LeftButton)
            return;
        blog(LOG_INFO, "[3d-pinfx] Corner %d drag end at %s",
             activePoint + 1, qPrintable(pointText(points[activePoint])));
        dragging = false;
        activePoint = -1;
        event->accept();
    }

private:
    QPoint pointPixel(int index) const
    {
        return QPoint(qRound(points[index].x() * width()),
                      qRound(points[index].y() * height()));
    }

    int hitTest(const QPoint &p) const
    {
        for (int i = 0; i < 4; ++i) {
            if (QLineF(p, pointPixel(i)).length() <= kHitRadius)
                return i;
        }
        return -1;
    }

    void updateHitMask()
    {
        QRegion hitRegion;
        for (int i = 0; i < 4; ++i)
            hitRegion += QRegion(pointPixel(i).x() - kHitRadius,
                                 pointPixel(i).y() - kHitRadius,
                                 kHitRadius * 2 + 1, kHitRadius * 2 + 1);
        setMask(hitRegion);
    }

    std::array<QPointF, 4> points;
    int activePoint = -1;
    bool dragging = false;
};

PinFXPreviewOverlay::PinFXPreviewOverlay(QObject *parent)
    : QObject(parent)
{
    scanTimer.setInterval(kScanIntervalMs);
    connect(&scanTimer, &QTimer::timeout, this,
            [this]() { findPreview(); });
}

PinFXPreviewOverlay::~PinFXPreviewOverlay()
{
    scanTimer.stop();
    if (overlay)
        delete overlay.data();
    blog(LOG_INFO, "[3d-pinfx] Preview overlay controller stopped");
}

void PinFXPreviewOverlay::start()
{
    blog(LOG_INFO, "[3d-pinfx] Searching for OBSBasicPreview widget");
    findPreview();
    if (!overlay)
        scanTimer.start();
}

bool PinFXPreviewOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == preview && event->type() == QEvent::Resize && overlay) {
        overlay->setGeometry(preview->rect());
        overlay->raise();
        blog(LOG_INFO, "[3d-pinfx] Preview resized: %dx%d",
             preview->width(), preview->height());
    }

    return QObject::eventFilter(watched, event);
}

void PinFXPreviewOverlay::findPreview()
{
    if (overlay && preview)
        return;

    ++scanCount;
    for (QWidget *window : QApplication::topLevelWidgets()) {
        const auto widgets = window->findChildren<QWidget *>();
        for (QWidget *widget : widgets) {
            if (QString::fromLatin1(widget->metaObject()->className()) !=
                QStringLiteral("OBSBasicPreview"))
                continue;

            preview = widget;
            widget->installEventFilter(this);
            overlay = new PinFXOverlayWidget(widget);
            overlay->setGeometry(widget->rect());
            overlay->show();
            overlay->raise();
            scanTimer.stop();

            blog(LOG_INFO,
                 "[3d-pinfx] OBS preview found: widget=%p parent=%p size=%dx%d visible=%d; overlay attached",
                 static_cast<void *>(widget),
                 static_cast<void *>(widget->parentWidget()),
                 widget->width(), widget->height(), widget->isVisible());
            return;
        }
    }

    if (scanCount == 1 || scanCount % 10 == 0)
        blog(LOG_INFO, "[3d-pinfx] OBSBasicPreview not found yet (scan %u)",
             scanCount);
}
