#include <QMessageBox>
#include "mainwindow.h"
#include "ui_mainwindow.h"

using namespace SimConfig;

MainWindow::MainWindow(QWidget* parent) :
    QMainWindow(parent),
    m_ui(new Ui::MainWindow),
    m_rendering_timer(new QTimer(this))
{
    m_ui->setupUi(this);

    connect(m_ui->central_widget, &RhiSceneWidget::errorOccurred,
        this, &MainWindow::sceneWidget_errorOccurred,
        Qt::ConnectionType::QueuedConnection);

    connect(m_ui->central_widget, &RhiSceneWidget::simulationReady,
        this, &MainWindow::sceneWidget_simulationReady,
        Qt::ConnectionType::QueuedConnection);

    connect(m_rendering_timer, &QTimer::timeout,
        m_ui->central_widget, qOverload<>(&QWidget::update),
        Qt::ConnectionType::QueuedConnection);

    QString error_message;
    const NBodyParams params{ ATTRACTION, RADIUS, TIME_STEP, MAX_DISTANCE, MAX_VELOCITY };
    if (!m_ui->central_widget->configure(NUM_POINTS, params, MAX_START_DISTANCE, MAX_START_VELOCITY,
            MAX_DISTANCE, error_message)) {
        QMessageBox error_dialog(this);
        error_dialog.setWindowTitle("Error");
        error_dialog.setIcon(QMessageBox::Icon::Critical);
        error_dialog.setText(error_message);
        error_dialog.setModal(true);
        error_dialog.setTextInteractionFlags(Qt::TextSelectableByMouse);
        error_dialog.exec();
        QApplication::quit();
    }
}

MainWindow::~MainWindow()
{
    delete m_rendering_timer;
    delete m_ui;
}

void MainWindow::sceneWidget_errorOccurred(const QString& error_message)
{
    QMessageBox error_dialog(this);
    error_dialog.setWindowTitle("Vulkan error");
    error_dialog.setIcon(QMessageBox::Icon::Critical);
    error_dialog.setText(error_message);
    error_dialog.setModal(true);
    error_dialog.setTextInteractionFlags(Qt::TextSelectableByMouse);
    error_dialog.exec();
    QApplication::quit();
}

void MainWindow::sceneWidget_simulationReady()
{
    m_rendering_timer->setSingleShot(false);
    m_rendering_timer->setInterval(RENDER_UPDATE_TIME_MS);
    m_rendering_timer->start();

    m_ui->central_widget->setZoom(MAX_DISTANCE);
}
