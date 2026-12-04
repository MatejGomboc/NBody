#include <QApplication>
#include "mainwindow.h"

int main(int argc, char* argv[])
{
    const QByteArray vulkan_icd = qgetenv("NBODY_VK_ICD");
    if (!vulkan_icd.isEmpty())
        qputenv("VK_ICD_FILENAMES", vulkan_icd);

    QApplication a(argc, argv);
    MainWindow w;
    w.showMaximized();
    return a.exec();
}
