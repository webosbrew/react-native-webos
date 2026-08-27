#include "WebOSImageView.h"

#include "ImageLoader.h"

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QString>
#include <QtCore/QUrl>

#include <react/renderer/graphics/ColorComponents.h>
#include <QtQuick/QQuickWindow>

#include <algorithm>
#include <vector>
#include <cstdio>

namespace facebook::react::webos {


WebOSImageView::WebOSImageView(QQuickItem *parent) : WebOSView(parent) {}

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

}  // namespace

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
        imageNode_ = new QSGGeometryNode();
        auto *geometry = new QSGGeometry(maskedAttributes(), 4);
        geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);
        imageNode_->setGeometry(geometry);
        imageNode_->setFlag(QSGNode::OwnsGeometry, true);

        material_ = new WebOSImageMaterial();
        imageNode_->setMaterial(material_);
        imageNode_->setFlag(QSGNode::OwnsMaterial, true);

        insertContentNode(root, imageNode_);
        imageDirty_ = true;
    }

    if (imageDirty_) {
        // The texture is the image as it was decoded. Nothing is baked into it, so
        // changing a tint costs an upload of nothing and a uniform.
        texture_.reset(window()->createTextureFromImage(image_));
        blur_.invalidate();
        imageDirty_ = false;
    }

    // The blur runs here rather than in the material because it needs a render target
    // between its two passes. It redraws only when the image or the radius changed, and
    // hands back a texture the material treats like any other.
    QSGTexture *drawn = texture_.get();
    if (blurRadius_ > 0) {
        if (QSGTexture *blurred = blur_.apply(window(), texture_.get(), blurRadius_)) {
            drawn = blurred;
        }
    }
    material_->setTexture(drawn);
    material_->setTint(tintColor_);
    material_->setColorFilter(colorFilter());

    // An image with a border radius is masked by it - the decoration material draws the
    // background and border, but the picture is a separate node and would otherwise paint
    // straight over the rounded corner. The padding box, so that a border stays visible.
    const BorderMetrics &metrics = borderMetrics();
    const bool rounded = metrics.borderRadii.topLeft.horizontal > 0 ||
                         metrics.borderRadii.topRight.horizontal > 0 ||
                         metrics.borderRadii.bottomLeft.horizontal > 0 ||
                         metrics.borderRadii.bottomRight.horizontal > 0 ||
                         metrics.borderRadii.topLeft.vertical > 0 ||
                         metrics.borderRadii.topRight.vertical > 0 ||
                         metrics.borderRadii.bottomLeft.vertical > 0 ||
                         metrics.borderRadii.bottomRight.vertical > 0;
    if (rounded) {
        const auto &widths = metrics.borderWidths;
        const QRectF padding = boundingRect().adjusted(widths.left, widths.top,
                                                       -widths.right, -widths.bottom);
        material_->setSelfMask(true, roundedRectFrom(padding,
                                                     innerRadii(metrics.borderRadii, widths)));
    } else {
        material_->setSelfMask(false, {});
    }

    RoundedRect ancestor;
    material_->setClip(effectiveClip(ancestor), ancestor);
    imageNode_->markDirty(QSGNode::DirtyMaterial);

    QRectF target;
    QRectF source;
    computeGeometry(target, source);

    // Texture coordinates are the source rectangle scaled into 0..1. Against the image's
    // own size, not the texture's: a blurred image is drawn from a smaller target than it
    // was decoded into, and `source` is in image pixels either way.
    const QSize imageSize = image_.size();
    QRectF uv(0, 0, 1, 1);
    if (!imageSize.isEmpty()) {
        uv = QRectF(source.x() / imageSize.width(), source.y() / imageSize.height(),
                    source.width() / imageSize.width(),
                    source.height() / imageSize.height());
    }
    auto *vertices = static_cast<MaskedVertex *>(imageNode_->geometry()->vertexData());
    const QPointF corners[4] = {target.topLeft(), target.topRight(), target.bottomLeft(),
                                target.bottomRight()};
    const QPointF uvs[4] = {uv.topLeft(), uv.topRight(), uv.bottomLeft(), uv.bottomRight()};
    for (int i = 0; i < 4; ++i) {
        vertices[i].set(static_cast<float>(corners[i].x()), static_cast<float>(corners[i].y()),
                        static_cast<float>(uvs[i].x()), static_cast<float>(uvs[i].y()));
    }
    imageNode_->markDirty(QSGNode::DirtyGeometry);
    return root;
}

}  // namespace facebook::react::webos
