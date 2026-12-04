#include <QApplication>
#include <QGuiApplication>
#include "mainwindow.h"
#include "selfcheck.h"

int main(int argc, char* argv[])
{
    const QByteArray vulkan_icd = qgetenv("NBODY_VK_ICD");
    if (!vulkan_icd.isEmpty())
        qputenv("VK_ICD_FILENAMES", vulkan_icd);

    bool check = false;
    for (int i = 1; i < argc; ++i)
        check = check || qstrcmp(argv[i], "--check") == 0;

    if (check) {
        // No window is opened, but QVulkanInstance needs a platform plugin that provides Vulkan (xcb, wayland);
        // the offscreen plugin does not. Headless: run under xvfb-run.
        QGuiApplication app(argc, argv);
        return runSelfCheck(app.arguments());
    }

    QApplication a(argc, argv);
    MainWindow w;
    w.showMaximized();
    return a.exec();
}
