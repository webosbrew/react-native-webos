#include "WebOSColorFilter.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace facebook::react::webos {

namespace {

// The luminance weights the Filter Effects specification uses for grayscale and saturate.
constexpr float kLumaR = 0.2126f;
constexpr float kLumaG = 0.7152f;
constexpr float kLumaB = 0.0722f;

void identity(float m[20]) {
    std::memset(m, 0, sizeof(float) * 20);
    m[0] = m[6] = m[12] = m[18] = 1.0f;
}

// rgb *= k, alpha untouched. brightness() and, with an offset, contrast().
void scaleMatrix(float m[20], float k, float offset) {
    identity(m);
    m[0] = m[6] = m[12] = k;
    m[4] = m[9] = m[14] = offset;
}

void saturateMatrix(float m[20], float s) {
    identity(m);
    m[0] = kLumaR + (1 - kLumaR) * s;
    m[1] = kLumaG - kLumaG * s;
    m[2] = kLumaB - kLumaB * s;
    m[5] = kLumaR - kLumaR * s;
    m[6] = kLumaG + (1 - kLumaG) * s;
    m[7] = kLumaB - kLumaB * s;
    m[10] = kLumaR - kLumaR * s;
    m[11] = kLumaG - kLumaG * s;
    m[12] = kLumaB + (1 - kLumaB) * s;
}

void hueRotateMatrix(float m[20], float degrees) {
    const float radians = degrees * static_cast<float>(M_PI) / 180.0f;
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    identity(m);
    m[0] = 0.213f + c * 0.787f - s * 0.213f;
    m[1] = 0.715f - c * 0.715f - s * 0.715f;
    m[2] = 0.072f - c * 0.072f + s * 0.928f;
    m[5] = 0.213f - c * 0.213f + s * 0.143f;
    m[6] = 0.715f + c * 0.285f + s * 0.140f;
    m[7] = 0.072f - c * 0.072f - s * 0.283f;
    m[10] = 0.213f - c * 0.213f - s * 0.787f;
    m[11] = 0.715f - c * 0.715f + s * 0.715f;
    m[12] = 0.072f + c * 0.928f + s * 0.072f;
}

void sepiaMatrix(float m[20], float k) {
    identity(m);
    m[0] = 0.393f + 0.607f * (1 - k);
    m[1] = 0.769f - 0.769f * (1 - k);
    m[2] = 0.189f - 0.189f * (1 - k);
    m[5] = 0.349f - 0.349f * (1 - k);
    m[6] = 0.686f + 0.314f * (1 - k);
    m[7] = 0.168f - 0.168f * (1 - k);
    m[10] = 0.272f - 0.272f * (1 - k);
    m[11] = 0.534f - 0.534f * (1 - k);
    m[12] = 0.131f + 0.869f * (1 - k);
}

void grayscaleMatrix(float m[20], float k) {
    // grayscale(k) is saturate(1 - k), which the specification says outright.
    saturateMatrix(m, 1.0f - k);
}

void invertMatrix(float m[20], float k) {
    // rgb' = k(1 - rgb) + (1 - k)rgb = rgb(1 - 2k) + k
    identity(m);
    m[0] = m[6] = m[12] = 1.0f - 2.0f * k;
    m[4] = m[9] = m[14] = k;
}

void opacityMatrix(float m[20], float k) {
    identity(m);
    m[18] = k;
}

float amountOf(const FilterFunction &filter, float fallback) {
    if (const auto *value = std::get_if<Float>(&filter.parameters)) {
        return static_cast<float>(*value);
    }
    return fallback;
}

}  // namespace

ColorFilter::ColorFilter(const std::vector<FilterFunction> &filters) {
    identity(m_);
    for (const FilterFunction &filter : filters) {
        float step[20];
        switch (filter.type) {
            case FilterType::Brightness:
                scaleMatrix(step, amountOf(filter, 1.0f), 0.0f);
                break;
            case FilterType::Contrast: {
                const float k = amountOf(filter, 1.0f);
                scaleMatrix(step, k, (1.0f - k) * 0.5f);
                break;
            }
            case FilterType::Grayscale:
                grayscaleMatrix(step, amountOf(filter, 1.0f));
                break;
            case FilterType::HueRotate:
                hueRotateMatrix(step, amountOf(filter, 0.0f));
                break;
            case FilterType::Invert:
                invertMatrix(step, amountOf(filter, 1.0f));
                break;
            case FilterType::Opacity:
                opacityMatrix(step, amountOf(filter, 1.0f));
                break;
            case FilterType::Saturate:
                saturateMatrix(step, amountOf(filter, 1.0f));
                break;
            case FilterType::Sepia:
                sepiaMatrix(step, amountOf(filter, 1.0f));
                break;
            case FilterType::Blur:
            case FilterType::DropShadow:
                // Not colour transforms. The caller routes these elsewhere.
                continue;
        }
        multiply(step);
        active_ = true;
    }
}

// this = rhs * this, so that filters apply left to right as CSS reads them.
void ColorFilter::multiply(const float rhs[20]) {
    float out[20];
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 5; ++col) {
            float sum = 0;
            for (int k = 0; k < 4; ++k) {
                sum += rhs[row * 5 + k] * m_[k * 5 + col];
            }
            if (col == 4) {
                sum += rhs[row * 5 + 4];
            }
            out[row * 5 + col] = sum;
        }
    }
    std::memcpy(m_, out, sizeof(out));
}

QColor ColorFilter::apply(const QColor &color) const {
    if (!active_) {
        return color;
    }
    const float in[4] = {static_cast<float>(color.redF()), static_cast<float>(color.greenF()),
                         static_cast<float>(color.blueF()),
                         static_cast<float>(color.alphaF())};
    float out[4];
    for (int row = 0; row < 4; ++row) {
        out[row] = m_[row * 5 + 4];
        for (int k = 0; k < 4; ++k) {
            out[row] += m_[row * 5 + k] * in[k];
        }
        out[row] = std::clamp(out[row], 0.0f, 1.0f);
    }
    return QColor::fromRgbF(out[0], out[1], out[2], out[3]);
}

bool ColorFilter::operator==(const ColorFilter &o) const {
    return active_ == o.active_ && std::memcmp(m_, o.m_, sizeof(m_)) == 0;
}

}  // namespace facebook::react::webos
