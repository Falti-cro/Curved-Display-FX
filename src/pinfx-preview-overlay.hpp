#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QList>

class PinFXPreviewOverlay final : public QObject {
public:
    explicit PinFXPreviewOverlay(QObject *parent = nullptr);
    ~PinFXPreviewOverlay() override;

    void start();

private:
    void findPreview();
    void updateOverlayGeometry();
    bool eventFilter(QObject *watched, QEvent *event) override;

    QTimer scanTimer;
    QPointer<QWidget> preview;
    QPointer<QWidget> overlay;
    QList<QPointer<QWidget>> handles;
    unsigned scanCount = 0;
};
