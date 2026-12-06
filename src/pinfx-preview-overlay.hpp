#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QPointF>

class PinFXOverlayWidget;

class PinFXPreviewOverlay final : public QObject {
public:
    explicit PinFXPreviewOverlay(QObject *parent = nullptr);
    ~PinFXPreviewOverlay() override;

    void start();

private:
    void findPreview();
    bool eventFilter(QObject *watched, QEvent *event) override;

    QTimer scanTimer;
    QPointer<QWidget> preview;
    QPointer<PinFXOverlayWidget> overlay;
    unsigned scanCount = 0;
};
