#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QPointF>

#include <array>

struct obs_source;

class PinFXPreviewOverlay final : public QObject {
public:
    explicit PinFXPreviewOverlay(QObject *parent = nullptr);
    ~PinFXPreviewOverlay() override;

    void start();
    void setEditTarget(obs_source *source, bool enabled);
    void clearEditTarget(obs_source *source);

private:
    void tick();
    void findPreview();
    void createOverlay();
    void updateOverlayGeometry();
    void updateVisibility();
    bool eventFilter(QObject *watched, QEvent *event) override;

    QTimer scanTimer;
    QPointer<QWidget> preview;
    QPointer<QWidget> overlay;
    QPointer<QWidget> filtersWindow;
    obs_source *targetSource = nullptr;
    bool editMode = false;
    bool targetSelected = false;
    bool propertyWindowActive = false;
    bool geometryInitialized = false;
    std::array<QPointF, 4> points;
};
