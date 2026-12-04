#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QTimer>
#include "simconfig.h"

QT_BEGIN_NAMESPACE
namespace Ui {
    class MainWindow;
}
QT_END_NAMESPACE

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow();

private:
    Ui::MainWindow* m_ui;
    QTimer* m_rendering_timer;

private slots:
    void sceneWidget_errorOccurred(const QString& error_message);
    void sceneWidget_simulationReady();
};

#endif // MAINWINDOW_H
