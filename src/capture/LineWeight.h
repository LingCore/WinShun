#pragma once

#include <QString>

#include <algorithm>
#include <cmath>

// How thick the frame round a selection is: the overlay's, the long
// screenshot's and the recording's, in whole screen pixels.
namespace ws::capture {

enum class LineWeight { Thin, Medium, Thick }; // 选区边框粗细 (GitHub #823)

inline LineWeight lineWeightFromName(const QString& name) // thin, medium, thick; anything else is thin
{
    const QString clean = name.trimmed().toLower();
    return clean == QStringLiteral("thick") ? LineWeight::Thick
        : clean == QStringLiteral("medium") ? LineWeight::Medium
                                            : LineWeight::Thin;
}

inline QString lineWeightName(LineWeight weight)
{
    switch (weight) {
    case LineWeight::Thin: break;
    case LineWeight::Medium: return QStringLiteral("medium");
    case LineWeight::Thick: return QStringLiteral("thick");
    }
    return QStringLiteral("thin");
}

// Thin is a logical pixel and a half, and never a single screen pixel, hard to
// see on a large or dense screen (GitHub #592).
inline int selectionLine(double dpr, LineWeight weight = LineWeight::Thin)
{
    const double logical = weight == LineWeight::Thick ? 4 : weight == LineWeight::Medium ? 2.5 : 1.5;
    return std::max(2, static_cast<int>(std::lround(logical * dpr)));
}

// The side of the selection's square handles: odd, centred on the edge, and
// out past the line however thick it is.
inline int selectionHandle(double dpr, LineWeight weight = LineWeight::Thin)
{
    return std::max(static_cast<int>(std::lround(7 * dpr)), 2 * selectionLine(dpr, weight) + 3) | 1;
}

} // namespace ws::capture
