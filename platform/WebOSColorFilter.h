/*
 * The CSS colour filters, as a matrix.
 *
 * `filter: grayscale(0.5) saturate(2)` is a chain, and every entry in that chain except
 * blur and drop-shadow is an affine transform of the colour - so the whole chain composes
 * into one 4x5 matrix (four output channels, five inputs counting the constant). Composing
 * on the CPU means a fragment costs one matrix multiply however long the chain.
 *
 * That matters more than it sounds, because it lets most of this port apply filters with no
 * shader work at all. A view's background and border are uniform colours: filtering them is
 * `apply()` on the CPU and nothing else changes. A gradient is a 256-entry ramp: filtering
 * it is 256 calls to `apply()` while the ramp is being built. Only textures - images and
 * text - need the matrix in the shader, and those materials have the uniform room for it.
 *
 * The matrices themselves are the ones in the Filter Effects specification, which is also
 * what every browser uses, so a filtered colour here matches a filtered colour on the web.
 */
#pragma once

#include <QtGui/QColor>

#include <react/renderer/graphics/Filter.h>

#include <vector>

namespace facebook::react::webos {

class ColorFilter {
public:
    // Builds the composed matrix. Blur and drop-shadow are not colour transforms and are
    // ignored here; the caller handles them.
    explicit ColorFilter(const std::vector<FilterFunction> &filters);

    // True when the chain contains at least one colour transform.
    bool isActive() const { return active_; }

    QColor apply(const QColor &color) const;

    // Row-major, four rows of five: r, g, b, a, constant.
    const float *matrix() const { return m_; }

    bool operator==(const ColorFilter &o) const;
    bool operator!=(const ColorFilter &o) const { return !(*this == o); }

private:
    void multiply(const float rhs[20]);

    float m_[20]{};
    bool active_{false};
};

}  // namespace facebook::react::webos
