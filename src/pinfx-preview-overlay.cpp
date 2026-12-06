#include "pinfx-preview-overlay.hpp"

#include <obs-module.h>

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QRegion>
#include <QPaintEvent>
#include <QWidget>
#include <algorithm>
#include <array>
#include <functional>

namespace {
constexpr int kHandleRadius = 8;
constexpr int kHandleWidgetSize = 36;
constexpr int kScanIntervalMs = 500;
using CornerPoints = std::array<QPointF, 4>;

QString pointText(const QPointF &p)
{
    return QStringLiteral("(%1, %2)").arg(p.x(), 0, 'f', 3).arg(p.y(), 0, 'f', 3);
}

QPoint pointPixel(const CornerPoints &points, int index, const QWidget *canvas)
{
    return QPoint(qRound(points[index].x() * canvas->width()),
                  qRound(points[index].y() * canvas->height()));
}

class PinFXOverlayWidget final : public QWidget {
public:
    explicit PinFXOverlayWidget(QWidget *parent, CornerPoints *cornerPoints)
        : QWidget(parent), points(cornerPoints)
    {
        setObjectName(QStringLiteral("PinFXDrawingOverlay"));
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAutoFillBackground(false);
        pointsValue = {QPointF(0.01, 0.01), QPointF(0.99, 0.01),
                       QPointF(0.99, 0.99), QPointF(0.01, 0.99)};
    }

    void paintEvent(QPaintEvent *) override
    {
        if (!points)
            return;
        QPainter painter(this);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(), Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor(255, 235, 0, 250), 3.0));
        for (int i = 0; i < 4; ++i)
            painter.drawLine(pointPixel(*points, i, this),
                             pointPixel(*points, (i + 1) % 4, this));
    }

private:
    CornerPoints pointsValue{};
    CornerPoints *points = nullptr;
};

class PinFXCornerHandle final : public QWidget {
public:
    PinFXCornerHandle(QWidget *parent, CornerPoints *cornerPoints,
                      QWidget *canvas, int corner, std::function<void()> changed)
        : QWidget(parent), points(cornerPoints), preview(canvas),
          index(corner), onChanged(std::move(changed))
    {
        setFixedSize(kHandleWidgetSize, kHandleWidgetSize);
        setAttribute(Qt::WA_TranslucentBackground);
        setAutoFillBackground(false);
        setMouseTracking(true);
        setCursor(Qt::SizeAllCursor);
        setObjectName(QStringLiteral("PinFXCornerHandle%1").arg(index + 1));
        updateCircleMask();
        updatePosition();
    }

    void updatePosition()
    {
        if (!points || !preview)
            return;
        const QPoint center = pointPixel(*points, index, preview);
        move(center.x() - width() / 2, center.y() - height() / 2);
        raise();
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(), Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor(55, 45, 0), 2));
        painter.setBrush(QColor(255, 235, 0, 255));
        painter.drawEllipse(rect().adjusted(2, 2, -2, -2));
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) {
            event->ignore();
            return;
        }
        dragging = true;
        dragOffset = QPoint();
        grabMouse();
        blog(LOG_INFO, "[3d-pinfx] Corner %d drag start at %s",
             index + 1, qPrintable(pointText((*points)[index])));
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!dragging || !points || !preview)
            return;
        const QPoint local = preview->mapFromGlobal(event->globalPosition().toPoint());
        (*points)[index] = QPointF(
            std::clamp(double(local.x()) / std::max(1, preview->width()), 0.01, 0.99),
            std::clamp(double(local.y()) / std::max(1, preview->height()), 0.01, 0.99));
        updatePosition();
        update();
        if (onChanged)
            onChanged();
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (!dragging || event->button() != Qt::LeftButton)
            return;
        dragging = false;
        releaseMouse();
        blog(LOG_INFO, "[3d-pinfx] Corner %d drag end at %s",
             index + 1, qPrintable(pointText((*points)[index])));
        event->accept();
    }

private:
    void updateCircleMask()
    {
        QRegion circle;
        circle += QRegion(rect(), QRegion::Ellipse);
        setMask(circle);
    }

    CornerPoints *points = nullptr;
    QPointer<QWidget> preview;
    int index = 0;
    bool dragging = false;
    QPoint dragOffset;
    std::function<void()> onChanged;
};
} // namespace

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
    for (auto &handle : handles) {
        if (handle)
            delete handle.data();
    }
    handles.clear();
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

void PinFXPreviewOverlay::updateOverlayGeometry()
{
    if (!preview || !overlay)
        return;
    overlay->setGeometry(preview->rect());
    overlay->raise();
    for (auto &handle : handles) {
        if (handle) {
            static_cast<PinFXCornerHandle *>(handle.data())->updatePosition();
            handle->raise();
        }
    }
}

bool PinFXPreviewOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == preview &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Show ||
         event->type() == QEvent::Move)) {
        updateOverlayGeometry();
        blog(LOG_INFO, "[3d-pinfx] Preview geometry updated: %dx%d visible=%d",
             preview->width(), preview->height(), preview->isVisible());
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

            if (!widget->isVisible() || widget->width() <= 100 ||
                widget->height() <= 100)
                continue;

            preview = widget;
            widget->installEventFilter(this);

            static CornerPoints points = {
                QPointF(0.01, 0.01), QPointF(0.99, 0.01),
                QPointF(0.99, 0.99), QPointF(0.01, 0.99)
            };

            overlay = new PinFXOverlayWidget(widget, &points);
            overlay->setGeometry(widget->rect());
            overlay->show();
            overlay->raise();

            for (int i = 0; i < 4; ++i) {
                auto *handle = new PinFXCornerHandle(
                    widget, &points, widget, i,
                    [this]() {
                        if (overlay)
                            overlay->update();
                        for (auto &item : handles) {
                            if (item)
                                static_cast<PinFXCornerHandle *>(item.data())->updatePosition();
                        }
                    });
                handles.append(handle);
                handle->show();
                handle->raise();
            }

            scanTimer.stop();
            blog(LOG_INFO,
                 "[3d-pinfx] Visible OBS preview found: widget=%p size=%dx%d; yellow drawing overlay and 4 independent handles attached",
                 static_cast<void *>(widget), widget->width(), widget->height());
            return;
        }
    }

    if (scanCount == 1 || scanCount % 10 == 0)
        blog(LOG_INFO, "[3d-pinfx] Visible OBSBasicPreview not found yet (scan %u)",
             scanCount);
}
