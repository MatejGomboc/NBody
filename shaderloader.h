#ifndef SHADERLOADER_H
#define SHADERLOADER_H

#include <rhi/qshader.h>
#include <QString>

// Loads a SPIR-V binary produced by slangc from the shader directory: <binary dir>/shaders,
// or $NBODY_SHADER_DIR when set. On failure returns an invalid QShader and fills error_message.
QShader loadSpirvShader(const QString& file_name, QShader::Stage stage, QString& error_message);

#endif // SHADERLOADER_H
