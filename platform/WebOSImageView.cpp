#include "WebOSImageView.h"

#include "ImageLoader.h"

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QString>
#include <QtCore/QUrl>
#include <QtGui/QPainter>

#include <react/renderer/graphics/ColorComponents.h>
#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGSimpleTextureNode>

#include <algorithm>
#include <vector>
#include <cstdio>

namespace facebook::react::webos {

WebOSImageView::WebOSImageView(QQuickItem *parent) : WebOSView(parent) {}

// A box blur run three times, which is the standard approximation of a Gaussian and is
// what every platform's blurRadius is in practice. Three passes because two still show
// their corners at a large radius and four cost more than they improve.
namespace {

// A local copy, as WebOSTextInputView also keeps: the one in WebOSView.cpp is in an
// anonymous namespace and not reachable from here.
QColor toQColor(const SharedColor &color) {
    if (!color) {
        return QColor();
    }
    const auto components = colorComponentsFromColor(color);
    return QColor::fromRgbF(components.red, components.green, components.blue,
                            components.alpha);
}

QImage blurred(const QImage &source, int radius) {
    if (radius <= 0 || source.isNull()) {
        return source;
    }
    QImage image = source.convertToFormat(QImage::Format_ARGB32);
    const int width = image.width();
    const int height = image.height();
    if (width == 0 || height == 0) {
        return image;
    }
    QImage scratch(width, height, QImage::Format_ARGB32);

    // A running sum, so the cost is one add and one subtract per pixel whatever the radius
    // is. The naive form - re-summing the window at every pixel - is fine on an icon and
    // takes seconds on a full-screen image, which is exactly the case a blurred backdrop
    // is used for.
    const auto pass = [radius](const QImage &in, QImage &out, int length, int lines,
                               bool horizontal) {
        const int window = radius * 2 + 1;
        std::vector<int> a(length), r(length), g(length), b(length);
        for (int line = 0; line < lines; ++line) {
            for (int i = 0; i < length; ++i) {
                const QRgb px = horizontal ? reinterpret_cast<const QRgb *>(in.constScanLine(line))[i]
                                           : reinterpret_cast<const QRgb *>(in.constScanLine(i))[line];
                a[i] = qAlpha(px); r[i] = qRed(px); g[i] = qGreen(px); b[i] = qBlue(px);
            }
            int sa = 0, sr = 0, sg = 0, sb = 0;
            // Edges are clamped rather than treated as transparent, which is what keeps a
            // blur from darkening the border of an image that runs to its own edge.
            for (int k = -radius; k <= radius; ++k) {
                const int j = std::clamp(k, 0, length - 1);
                sa += a[j]; sr += r[j]; sg += g[j]; sb += b[j];
            }
            for (int i = 0; i < length; ++i) {
                const QRgb avg = qRgba(sr / window, sg / window, sb / window, sa / window);
                if (horizontal) {
                    reinterpret_cast<QRgb *>(out.scanLine(line))[i] = avg;
                } else {
                    reinterpret_cast<QRgb *>(out.scanLine(i))[line] = avg;
                }
                const int add = std::clamp(i + radius + 1, 0, length - 1);
                const int drop = std::clamp(i - radius, 0, length - 1);
                sa += a[add] - a[drop]; sr += r[add] - r[drop];
                sg += g[add] - g[drop]; sb += b[add] - b[drop];
            }
        }
    };

    // Three passes, which is the standard approximation of a Gaussian: two still show
    // their corners at a large radius and four cost more than they improve.
    for (int i = 0; i < 3; ++i) {
        pass(image, scratch, width, height, true);
        pass(scratch, image, height, width, false);
    }
    return image;
}

}  // namespace

// tintColor replaces every colour while keeping the alpha, which is what makes a
// single-colour icon usable at more than one colour. SourceIn is exactly that operation.
QImage WebOSImageView::effectsApplied(const QImage &source) const {
    QImage image = blurred(source, static_cast<int>(blurRadius_));
    if (tintColor_.isValid() && tintColor_.alpha() != 0) {
        image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&image);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(image.rect(), tintColor_);
    }
    return image;
}

void WebOSImageView::applyImageProps(const ImageProps &props) {
    resizeMode_ = props.resizeMode;

    const QColor tint = toQColor(props.tintColor);
    const qreal blur = props.blurRadius;
    if (tint != tintColor_ || !qFuzzyCompare(blur + 1, blurRadius_ + 1)) {
        tintColor_ = tint;
        blurRadius_ = blur;
        // The decoded image is kept as it arrived, so changing an effect re-applies from
        // the original rather than compounding onto what the last one produced.
        imageDirty_ = true;
        update();
    }

    // The first source that names anything. React Native sends several when an app gives
    // it a set to choose from by size; without a network fetch there is nothing to choose
    // on, so the first is as good as the algorithm.
    std::string uri;
    if (!props.sources.empty()) {
        uri = props.sources.front().uri;
    }
    if (uri == uri_) {
        update();
        return;
    }

    uri_ = uri;
    image_ = QImage();
    imageDirty_ = true;
    update();

    // Asynchronous, and `this` is watched rather than captured: on a television a view is
    // unmounted the moment its row scrolls away, which is often before its artwork has
    // finished decoding.
    ImageLoader::instance().load(QString::fromStdString(uri), this,
                                 [this, uri](const QImage &image) {
                                     // A later source may have been set while this one was
                                     // in flight; the last one asked for is the one shown.
                                     if (uri != uri_) {
                                         return;
                                     }
                                     image_ = image;
                                     imageDirty_ = true;
                                     update();
                                 });
}

void WebOSImageView::computeGeometry(QRectF &target, QRectF &source) const {
    const QRectF bounds = boundingRect();
    source = QRectF(0, 0, image_.width(), image_.height());
    target = bounds;

    if (image_.isNull() || bounds.isEmpty()) {
        return;
    }

    const qreal imageRatio = static_cast<qreal>(image_.width()) / image_.height();
    const qreal boundsRatio = bounds.width() / bounds.height();

    switch (resizeMode_) {
        case ImageResizeMode::Contain: {
            // The whole image, letterboxed.
            QSizeF size = imageRatio > boundsRatio
                          ? QSizeF(bounds.width(), bounds.width() / imageRatio)
                          : QSizeF(bounds.height() * imageRatio, bounds.height());
            target = QRectF(bounds.x() + (bounds.width() - size.width()) / 2,
                            bounds.y() + (bounds.height() - size.height()) / 2,
                            size.width(), size.height());
            break;
        }
        case ImageResizeMode::Cover: {
            // The whole box, cropping the image - so the crop is expressed as a source
            // rectangle rather than by drawing outside the item.
            QSizeF size = imageRatio > boundsRatio
                          ? QSizeF(image_.height() * boundsRatio, image_.height())
                          : QSizeF(image_.width(), image_.width() / boundsRatio);
            source = QRectF((image_.width() - size.width()) / 2,
                            (image_.height() - size.height()) / 2, size.width(), size.height());
            break;
        }
        case ImageResizeMode::Center: {
            // Actual size, centred - and behaving like Contain when it does not fit.
            if (image_.width() <= bounds.width() && image_.height() <= bounds.height()) {
                target = QRectF(bounds.x() + (bounds.width() - image_.width()) / 2,
                                bounds.y() + (bounds.height() - image_.height()) / 2,
                                image_.width(), image_.height());
            } else {
                QSizeF size = imageRatio > boundsRatio
                              ? QSizeF(bounds.width(), bounds.width() / imageRatio)
                              : QSizeF(bounds.height() * imageRatio, bounds.height());
                target = QRectF(bounds.x() + (bounds.width() - size.width()) / 2,
                                bounds.y() + (bounds.height() - size.height()) / 2,
                                size.width(), size.height());
            }
            break;
        }
        case ImageResizeMode::Repeat:
            // Tiling needs a texture wrap mode the simple node does not expose; stretching
            // is wrong but visible, which beats drawing nothing.
        case ImageResizeMode::Stretch:
        case ImageResizeMode::None:
            break;
    }
}

QSGNode *WebOSImageView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) {
    QSGNode *root = WebOSView::updatePaintNode(oldNode, data);
    if (nodeWasRebuilt()) {
        imageNode_ = nullptr;
        imageDirty_ = true;
    }

    if (image_.isNull() || width() <= 0 || height() <= 0) {
        if (imageNode_ != nullptr) {
            root->removeChildNode(imageNode_);
            delete imageNode_;
            imageNode_ = nullptr;
        }
        return root;
    }

    if (imageNode_ == nullptr) {
        imageNode_ = new QSGSimpleTextureNode();
        imageNode_->setOwnsTexture(true);
        imageNode_->setFiltering(QSGTexture::Linear);
        insertContentNode(root, imageNode_);
        imageDirty_ = true;
    }

    if (imageDirty_) {
        imageNode_->setTexture(window()->createTextureFromImage(effectsApplied(image_)));
        imageDirty_ = false;
    }

    QRectF target;
    QRectF source;
    computeGeometry(target, source);
    imageNode_->setRect(target);
    imageNode_->setSourceRect(source);
    return root;
}

}  // namespace facebook::react::webos
