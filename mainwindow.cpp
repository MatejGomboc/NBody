#include <QApplication>
#include <QMessageBox>
#include <QStatusBar>
#include "mainwindow.h"
#include "ui_mainwindow.h"

using namespace SimConfig;

MainWindow::MainWindow(QWidget* parent) :
    QMainWindow(parent),
    m_ui(new Ui::MainWindow),
    m_rendering_timer(new QTimer(this))
{
    m_ui->setupUi(this);

    connect(m_ui->central_widget, &RhiSceneWidget::errorOccurred, this, &MainWindow::sceneWidget_errorOccurred, Qt::QueuedConnection);
    connect(m_ui->central_widget, &RhiSceneWidget::simulationReady, this, &MainWindow::sceneWidget_simulationReady, Qt::QueuedConnection);
    connect(m_rendering_timer, &QTimer::timeout, this, [this] {
        m_ui->central_widget->update();
        const double years = static_cast<double>(m_ui->central_widget->stepCount()) * TIME_STEP;
        m_ui->status_bar->showMessage(QStringLiteral("%1 stars   t = %2 Myr   (mouse wheel: zoom)")
                                          .arg(NUM_POINTS)
                                          .arg(years * 1e-6, 0, 'f', 3));
    });

    const NBodyParams params{ ATTRACTION, SOFTENING, TIME_STEP, ITERATIONS };
    m_ui->central_widget->configure(params, makeCluster(NUM_POINTS, CLUSTER_RADIUS, ATTRACTION, VIRIAL_RATIO, ROTATION, SEED), VIEW_RADIUS);
}

MainWindow::~MainWindow()
{
    delete m_ui;
}

void MainWindow::sceneWidget_errorOccurred(const QString& error_message)
{
    m_rendering_timer->stop();
    QMessageBox::critical(this, QStringLiteral("Vulkan error"), error_message);
    QApplication::quit();
}

void MainWindow::sceneWidget_simulationReady()
{
    m_rendering_timer->start(RENDER_UPDATE_TIME_MS);
}
