#include "WebOSRoundedRect.h"

#include <algorithm>
#include <cstring>

namespace facebook::react::webos {

bool RoundedRect::operator==(const RoundedRect &o) const {
    return x == o.x && y == o.y && width == o.width && height == o.height &&
           std::memcmp(radiiH, o.radiiH, sizeof(radiiH)) == 0 &&
           std::memcmp(radiiV, o.radiiV, sizeof(radiiV)) == 0;
}

RoundedRect roundedRectFrom(const QRectF &rect, const BorderRadii &radii) {
    RoundedRect out;
    out.x = static_cast<float>(rect.x());
    out.y = static_cast<float>(rect.y());
    out.width = static_cast<float>(std::max<qreal>(0, rect.width()));
    out.height = static_cast<float>(std::max<qreal>(0, rect.height()));
    out.radiiH[0] = radii.topLeft.horizontal;
    out.radiiV[0] = radii.topLeft.vertical;
    out.radiiH[1] = radii.topRight.horizontal;
    out.radiiV[1] = radii.topRight.vertical;
    out.radiiH[2] = radii.bottomRight.horizontal;
    out.radiiV[2] = radii.bottomRight.vertical;
    out.radiiH[3] = radii.bottomLeft.horizontal;
    out.radiiV[3] = radii.bottomLeft.vertical;
    return out;
}

BorderRadii innerRadii(const BorderRadii &radii, const BorderWidths &widths) {
    auto shrink = [](float radius, float width) { return std::max(0.0f, radius - width); };
    BorderRadii inner{};
    inner.topLeft = {shrink(radii.topLeft.horizontal, widths.left),
                     shrink(radii.topLeft.vertical, widths.top)};
    inner.topRight = {shrink(radii.topRight.horizontal, widths.right),
                      shrink(radii.topRight.vertical, widths.top)};
    inner.bottomRight = {shrink(radii.bottomRight.horizontal, widths.right),
                         shrink(radii.bottomRight.vertical, widths.bottom)};
    inner.bottomLeft = {shrink(radii.bottomLeft.horizontal, widths.left),
                        shrink(radii.bottomLeft.vertical, widths.bottom)};
    return inner;
}

}  // namespace facebook::react::webos
