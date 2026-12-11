#pragma once

#include <QByteArray>
#include <QImage>

namespace ws::models {

// A Targa picture, which Qt does not read and game assets are full of: true
// colour or grey, plain or run-length packed. A null image for anything else.
QImage readTga(const QByteArray& bytes);

} // namespace ws::models
