#include "WebOSImageView.h"

#include <react/renderer/components/image/ImageEventEmitter.h>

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


WebOSImageView::WebOSImageView(QQuickItem *parent) : WebOSView(parent) {
    fadeIn_.setEasingCurve(QEasingCurve::OutCubic);
    connect(&fadeIn_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        fadeOpacity_ = value.toReal();
        update();
    });}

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
    // fadeDuration arrives whether or not JavaScript sends it: ImageProps.h defaults it to
    // 300, so this fade has been running on every image since it was written. The comment
    // that used to sit here said the opposite - that the prop never arrives because React
    // Native declares it only in the ANDROID branch of ImageViewNativeComponent's view
    // config and this platform takes the iOS branch. That much is true, and it is why an
    // app could not turn the fade OFF; it never stopped the default turning it on.
    //
    // js/ImageViewNativeComponent.webos.js declares it now, so an app can choose a
    // duration or pass 0 and have images appear at once. An image already in the cache does
    // not fade whatever this says; see below. overlayColor really is inert.
    fadeDuration_ = static_cast<int>(props.fadeDuration);

    // defaultSource is what shows while the real one loads; loadingIndicatorSource is the
    // same idea under Android's name, and whichever the app set is the one used.
    std::string placeholder = props.defaultSource.uri;
    if (placeholder.empty()) {
        placeholder = props.loadingIndicatorSource.uri;
    }
    if (placeholder != placeholderUri_) {
        placeholderUri_ = placeholder;
        placeholderImage_ = QImage();
        beginLoad(QString::fromStdString(placeholder), true);
    }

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
    beginLoad(QString::fromStdString(uri), false);
}

const ImageEventEmitter *WebOSImageView::imageEmitter() const {
    // Not gated on shouldNotifyLoadEvents: that prop only exists in the Android branch of
    // ImageViewNativeComponent's view config, and this platform takes the iOS branch -
    // where the renderer is expected to emit unconditionally. Gating on it meant no image
    // event ever fired.
    return dynamic_cast<const ImageEventEmitter *>(eventEmitter().get());
}

// Starts a load and reports it. Nothing here emitted a load event at all before, so
// RNTester's Image Loading Events page sat empty and every app waiting on onLoad waited
// forever.
void WebOSImageView::beginLoad(const QString &uri, bool isDefault) {
    if (uri.isEmpty()) {
        return;
    }
    if (!isDefault) {
        if (const auto *events = imageEmitter()) {
            events->onLoadStart();
        }
    }

    // Asynchronous, and `this` is watched rather than captured: on a television a view is
    // unmounted the moment its row scrolls away, which is often before its artwork has
    // finished decoding.
    const std::string wanted = uri.toStdString();
    // Set for the duration of the call: ImageLoader delivers a cache hit synchronously, on
    // purpose, so a callback that runs before load() returns is one whose pixels were
    // already in hand. Those must not fade. The fade exists to cover the wait for a decode
    // or a network round trip, and covering a wait that did not happen is what made a
    // recycled row of images shimmer - every remount restarting a 300ms fade from zero,
    // while the tiles were replaced every 150ms and so never finished one.
    deliveredFromCache_ = true;
    ImageLoader::instance().load(uri, this, [this, wanted, isDefault](const QImage &image) {
        if (isDefault) {
            // A placeholder that arrives after the real image is not worth showing.
            if (wanted != placeholderUri_ || !image_.isNull()) {
                return;
            }
            placeholderImage_ = image;
            imageDirty_ = true;
            update();
            return;
        }
        // A later source may have been set while this one was in flight; the last one
        // asked for is the one shown.
        if (wanted != uri_) {
            return;
        }
        const auto *events = imageEmitter();
        if (image.isNull()) {
            if (events != nullptr) {
                ImageErrorInfo error;
                error.error = "could not load " + wanted;
                events->onError(error);
                events->onLoadEnd();
            }
            return;
        }
        image_ = image;
        imageDirty_ = true;
        if (fadeDuration_ > 0 && !deliveredFromCache_) {
            fadeOpacity_ = 0;
            fadeIn_.stop();
            fadeIn_.setStartValue(0.0);
            fadeIn_.setEndValue(1.0);
            fadeIn_.setDuration(fadeDuration_);
            fadeIn_.start();
        } else {
            fadeOpacity_ = 1;
        }
        update();
        if (events != nullptr) {
            ImageSource source;
            source.uri = wanted;
            source.size = {static_cast<Float>(image.width()),
                           static_cast<Float>(image.height())};
            events->onLoad(source);
            events->onLoadEnd();
        }
    });
    deliveredFromCache_ = false;
}

void WebOSImageView::computeGeometry(QRectF &target, QRectF &source) const {
    const QRectF bounds = boundingRect();
    source = QRectF(0, 0, shown_.width(), shown_.height());
    target = bounds;

    if (shown_.isNull() || bounds.isEmpty()) {
        return;
    }

    const qreal imageRatio = static_cast<qreal>(shown_.width()) / shown_.height();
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
                          ? QSizeF(shown_.height() * boundsRatio, shown_.height())
                          : QSizeF(shown_.width(), shown_.width() / boundsRatio);
            source = QRectF((shown_.width() - size.width()) / 2,
                            (shown_.height() - size.height()) / 2, size.width(), size.height());
            break;
        }
        case ImageResizeMode::Center: {
            // Actual size, centred - and behaving like Contain when it does not fit.
            if (shown_.width() <= bounds.width() && shown_.height() <= bounds.height()) {
                target = QRectF(bounds.x() + (bounds.width() - shown_.width()) / 2,
                                bounds.y() + (bounds.height() - shown_.height()) / 2,
                                shown_.width(), shown_.height());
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
        // The scene graph threw the old tree away, taking the material and the texture it
        // owned with it. Nothing here is deleted by hand for that reason.
        fadeNode_ = nullptr;
        imageNode_ = nullptr;
        material_ = nullptr;
        imageDirty_ = true;
    }

    // The placeholder stands in until the real image arrives. Everything below - geometry,
    // masks, effects - then works on whichever one is being shown.
    const bool showingPlaceholder = image_.isNull() && !placeholderImage_.isNull();
    if (showingPlaceholder && shown_.cacheKey() != placeholderImage_.cacheKey()) {
        shown_ = placeholderImage_;
        imageDirty_ = true;
    } else if (!image_.isNull() && shown_.cacheKey() != image_.cacheKey()) {
        shown_ = image_;
        imageDirty_ = true;
    }

    if (shown_.isNull() || width() <= 0 || height() <= 0) {
        if (fadeNode_ != nullptr) {
            root->removeChildNode(fadeNode_);
            delete fadeNode_;
            fadeNode_ = nullptr;
            imageNode_ = nullptr;
            // Both of these were missing. The material belongs to the node just deleted,
            // so the pointer is dangling from here on; and the texture it owned went with
            // it, so whatever is built next has to upload again or draw nothing.
            material_ = nullptr;
            imageDirty_ = true;
        }
        return root;
    }

    if (imageNode_ == nullptr) {
        // An opacity node above the image, so fadeDuration multiplies with whatever
        // opacity the view already has rather than replacing it - and so the fade costs
        // nothing to draw when it is not running.
        fadeNode_ = new QSGOpacityNode();
        insertContentNode(root, fadeNode_);
        imageNode_ = new WebOSImageNode();
        auto *geometry = new QSGGeometry(maskedAttributes(), 4);
        geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);
        imageNode_->setGeometry(geometry);
        imageNode_->setFlag(QSGNode::OwnsGeometry, true);

        material_ = new WebOSImageMaterial();
        imageNode_->setMaterial(material_);
        imageNode_->setFlag(QSGNode::OwnsMaterial, true);

        fadeNode_->appendChildNode(imageNode_);
        imageDirty_ = true;
    }
    if (fadeNode_ != nullptr) {
        fadeNode_->setOpacity(fadeOpacity_);
    }

    if (imageDirty_) {
        // The texture is the image as it was decoded. Nothing is baked into it, so
        // changing a tint costs an upload of nothing and a uniform.
        //
        // Handed to the MATERIAL rather than held here: this item is destroyed on the GUI
        // thread while its node is deleted later by the scene graph, so a texture owned by
        // the item outlives nothing and can be freed while a batch is still queued to draw
        // it. See WebOSImageMaterial::setOwnedTexture.
        material_->setOwnedTexture(window()->createTextureFromImage(shown_));
        imageNode_->blur.invalidate();
        imageDirty_ = false;
    }

    // The blur runs here rather than in the material because it needs a render target
    // between its two passes. It redraws only when the image or the radius changed, and
    // hands back a texture the material treats like any other.
    //
    // Called unconditionally, radius or no radius - that is issue #48. apply() releases its
    // framebuffers itself when the radius reaches zero (WebOSBlurPass.cpp:186-190), so
    // guarding the CALL on `blurRadius_ > 0`, as this did, made that path unreachable:
    // animating blurRadius back to 0 - focus sharpens the poster, the ordinary television
    // pattern - stopped calling apply() rather than telling it to let go, and two RGBA
    // render targets at image resolution stayed allocated for the life of the node. The
    // radius still decides which texture is DRAWN, which is all it was ever needed for.
    //
    // Borrowed, and safe to borrow: the pass hangs off the node (see WebOSImageNode),
    // so its result and the framebuffer behind it live exactly as long as the node
    // that draws them.
    QSGTexture *drawn = material_->ownedTexture();
    if (QSGTexture *blurred = imageNode_->blur.apply(window(), drawn, blurRadius_)) {
        drawn = blurred;
    }
    material_->setTexture(drawn);
    material_->setTint(tintColor_);
    material_->setColorFilter(colorFilter());
    material_->setBlendMode(effectiveBlendMode());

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
    const QSize imageSize = shown_.size();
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
