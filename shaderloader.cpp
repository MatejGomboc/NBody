#include <QByteArray>
#include <QCoreApplication>
#include <QFile>
#include "shaderloader.h"

namespace {

QString shaderDirPath()
{
    const QByteArray env = qgetenv("NBODY_SHADER_DIR");
    if (!env.isEmpty())
        return QString::fromLocal8Bit(env);
    return QCoreApplication::applicationDirPath() + QStringLiteral("/shaders");
}

}

QShader loadSpirvShader(const QString& file_name, QShader::Stage stage, QString& error_message)
{
    QFile f(shaderDirPath() + QLatin1Char('/') + file_name);
    if (!f.open(QIODevice::ReadOnly)) {
        error_message = QStringLiteral("Cannot open shader file %1").arg(f.fileName());
        return QShader();
    }
    QShader shader;
    shader.setStage(stage);
    shader.setShader(QShaderKey(QShader::SpirvShader, QShaderVersion(100)), QShaderCode(f.readAll(), QByteArrayLiteral("main")));
    if (!shader.isValid())
        error_message = QStringLiteral("Invalid SPIR-V shader %1").arg(f.fileName());
    return shader;
}
