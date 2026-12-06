#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>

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
    void installEditor();

    QTimer scanTimer;
    QPointer<QWidget> filtersWindow;
    QPointer<QWidget> propertiesContainer;
    QPointer<QWidget> editor;
    obs_source *targetSource = nullptr;
    bool editMode = false;
};
