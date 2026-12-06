#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QWindow>

#include <array>
#include <mutex>

#include <obs.h>

class PinFXPreviewOverlay final : public QObject {
public:
    explicit PinFXPreviewOverlay(QObject *parent = nullptr);
    ~PinFXPreviewOverlay() override;

    void start();
    void setEditTarget(obs_source *source, bool enabled);
    void clearEditTarget(obs_source *source);
    static void registerGuideSource();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void tick();
    void detachDrawCallback();
    void updateGuideObject(obs_source_t *target, obs_source_t *filter);
    void removeGuideObject();
    static void drawPreview(void *data, uint32_t cx, uint32_t cy);
    void drawHandles(uint32_t cx, uint32_t cy);

    QTimer scanTimer;
    QPointer<QWidget> filtersWindow;
    QPointer<QWidget> displayWidget;
    QPointer<QWindow> displayWindow;

    std::mutex stateMutex;
    obs_source_t *targetSource = nullptr;
    obs_source_t *filterSource = nullptr;
    obs_source_t *guideSource = nullptr;
    obs_scene_t *guideScene = nullptr;
    obs_display_t *displayHandle = nullptr;
    gs_texrender_t *lineRender = nullptr;
    bool editMode = false;
    int draggingCorner = -1;
    int draggingEdge = -1;
    bool draggingWhole = false;
    std::array<double, 8> dragStartCorners{};
    double dragStartX = 0.0;
    double dragStartY = 0.0;
};
