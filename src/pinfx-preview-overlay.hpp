#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QCursor>
#include <QWindow>
#include <QListWidget>

#include <array>
#include <QString>
#include <mutex>

#include <obs.h>
#include <obs-frontend-api.h>

class PinFXPreviewOverlay final : public QObject {
public:
    explicit PinFXPreviewOverlay(QObject *parent = nullptr);
    ~PinFXPreviewOverlay() override;

    void start();
    void setEditTarget(obs_source *source, bool enabled);
    void clearEditTarget(obs_source *source);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void tick();
    bool applyFilterWindowLayout(QWidget *window);
    void detachDrawCallback();
    void resetForSceneCollection();
    static void frontendEvent(enum obs_frontend_event event, void *data);
    static void drawPreview(void *data, uint32_t cx, uint32_t cy);
    void drawHandles(uint32_t cx, uint32_t cy);

    QTimer scanTimer;
    QTimer shiftCursorTimer;
    Qt::CursorShape edgeNormalCursor = Qt::ArrowCursor;
    Qt::CursorShape edgeShiftCursor = Qt::ArrowCursor;
    bool shiftCursorShiftDown = false;
    bool hoveringEdge = false;
    bool hoveringCorner = false;
    QPointer<QWidget> filtersWindow;
    QPointer<QListWidget> effectFilterList;
    QPointer<QListWidget> asyncFilterList;
    QPointer<QListWidget> activeFilterList;
    QPointer<QWidget> displayWidget;
    QPointer<QWindow> displayWindow;

    std::mutex stateMutex;
    obs_weak_source_t *targetSource = nullptr;
    obs_weak_source_t *filterSource = nullptr;
    obs_display_t *displayHandle = nullptr;
    uint32_t originalDisplayBackgroundColor = 0;
    bool hasOriginalDisplayBackgroundColor = false;
    bool editMode = false;
    bool filterSelected = false;
    int draggingCorner = -1;
    int draggingBezier = -1;
    double dragStartBezierValue = 0.0;
    double dragStartBezierX = 0.0;
    std::array<double,16> dragStartUndoState{};
    QString dragStartParentName;
    QString dragStartFilterName;
    int draggingEdge = -1;
    bool draggingWhole = false;
    std::array<double, 8> dragStartCorners{};
    double dragStartX = 0.0;
    double dragStartY = 0.0;
    QString lastDiagnosticSnapshot;
};
