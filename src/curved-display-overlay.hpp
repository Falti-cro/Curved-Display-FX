#pragma once
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#include <obs.h>
#include <obs-frontend-api.h>
class CurvedDisplayOverlay final : public QObject {
public:
 explicit CurvedDisplayOverlay(obs_source_t *filter, QObject *parent=nullptr);
 ~CurvedDisplayOverlay() override;
protected:
 bool eventFilter(QObject *watched,QEvent *event) override;
private:
 void scan();
 void detach();
 static void draw(void *data,uint32_t cx,uint32_t cy);
 void drawContour(uint32_t cx,uint32_t cy);
 QTimer timer;
 QPointer<QWidget> filtersWindow,displayWidget;
 QPointer<QWindow> displayWindow;
 obs_weak_source_t *filterSource=nullptr;
 obs_display_t *displayHandle=nullptr;
};
