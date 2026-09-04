#include "WebOSImageView.h"

#include <react/renderer/components/image/ImageEventEmitter.h>

#include "ImageLoader.h"

#include <glog/logging.h>

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QString>
#include <QtCore/QUrl>

#include <react/renderer/graphics/ColorComponents.h>
#include <QtQuick/QQuickWindow>

#include <algorithm>
#include <cmath>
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

// Whether capInsets asks for anything at all. The prop arrives on every image with all
// four edges at zero, which is not a nine-slice.
bool wantsNineSlice(const EdgeInsets &insets) {
    return insets.left > 0 || insets.top > 0 || insets.right > 0 || insets.bottom > 0;
}

// Which of the sources to draw.
//
// This took sources.front() and said that without a network fetch there was nothing to
// choose on. There is: every source carries the scale it was authored for, which is what
// `srcSet={"a.png 1x, a@2x.png 2x"}` and `require()`d @2x assets both express, and the one
// to draw is the one closest to the screen's own scale. Taking the first meant a srcSet
// listing 2x before 1x drew the 2x image on a 1x panel - twice the decode, twice the
// memory, no more detail.
const ImageSource *chooseSource(const std::vector<ImageSource> &sources, qreal displayScale) {
    const ImageSource *best = nullptr;
    qreal bestDistance = 0;
    for (const auto &source : sources) {
        if (source.uri.empty()) {
            continue;
        }
        // A source with no scale of its own counts as 1x; conversions.h gives 0 to assets
        // marked deprecated, and 0 would otherwise always look furthest away.
        const qreal scale = source.scale > 0 ? static_cast<qreal>(source.scale) : 1.0;
        const qreal distance = std::abs(scale - displayScale);
        // Strictly closer, so equal candidates keep the order JavaScript listed them in.
        if (best == nullptr || distance < bestDistance) {
            best = &source;
            bestDistance = distance;
        }
    }
    return best;
}

// The fetch an ImageSource describes, not just the address. headers/method/body have been
// in ImageSource since Fabric and were dropped on the floor here - see ImageLoader.h.
ImageRequest requestFor(const ImageSource &source) {
    ImageRequest request;
    request.uri = QString::fromStdString(source.uri);
    request.headers.reserve(source.headers.size());
    for (const auto &header : source.headers) {
        request.headers.emplace_back(QString::fromStdString(header.first),
                                     QString::fromStdString(header.second));
    }
    request.method = QString::fromStdString(source.method);
    // Not QByteArray::fromStdString, which is Qt 5.4: the floor here is Qt 5.0 on webOS
    // 4.4.2. What catches a call like that is the webosbrew-ipk-verify target, which diffs
    // every symbol the ipk imports against the firmware dumps - a Qt call newer than the
    // floor compiles and links perfectly well here and fails only when an old set tries to
    // bind it, so no build and no test on a modern panel finds one. Read its output
    // unfiltered rather than grepping it for the call just added: it prints a heading per
    // firmware, and grepping hides every other gap, which is how the list grew.
    request.body = QByteArray(source.body.data(), static_cast<int>(source.body.size()));
    return request;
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

    // capInsets. Parsed by ImageProps and read by nothing until now, which made it the
    // quietest of the failures in issue #24: a nine-slice button background drew as one
    // stretched picture, corners and all.
    if (capInsets_ != props.capInsets) {
        capInsets_ = props.capInsets;
        update();
    }

    // defaultSource is what shows while the real one loads; loadingIndicatorSource is the
    // same idea under Android's name, and whichever the app set is the one used.
    std::string placeholder = props.defaultSource.uri;
    if (placeholder.empty()) {
        placeholder = props.loadingIndicatorSource.uri;
    }
    if (placeholder != placeholderUri_) {
        placeholderUri_ = placeholder;
        placeholderImage_ = QImage();
        ImageRequest placeholderRequest;
        placeholderRequest.uri = QString::fromStdString(placeholder);
        beginLoad(placeholderRequest, true);
    }

    // Televisions are 1x panels, but ask rather than assume: the desktop host runs on
    // whatever the developer's monitor is, and a 2x screen should get the 2x source.
    const qreal displayScale = window() != nullptr ? window()->devicePixelRatio() : 1.0;
    ImageRequest request;
    if (const ImageSource *chosen = chooseSource(props.sources, displayScale)) {
        request = requestFor(*chosen);
    }

    // By key, not by uri: the same url with a different Authorization header is a different
    // image, and comparing urls would have shown the first one forever.
    const QString key = request.cacheKey();
    if (key == requestKey_) {
        update();
        return;
    }

    requestKey_ = key;
    image_ = QImage();
    imageDirty_ = true;
    update();
    beginLoad(request, false);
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
void WebOSImageView::beginLoad(const ImageRequest &request, bool isDefault) {
    if (request.uri.isEmpty()) {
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
    const std::string wantedUri = request.uri.toStdString();
    const QString wanted = request.cacheKey();
    // Set for the duration of the call: ImageLoader delivers a cache hit synchronously, on
    // purpose, so a callback that runs before load() returns is one whose pixels were
    // already in hand. Those must not fade. The fade exists to cover the wait for a decode
    // or a network round trip, and covering a wait that did not happen is what made a
    // recycled row of images shimmer - every remount restarting a 300ms fade from zero,
    // while the tiles were replaced every 150ms and so never finished one.
    deliveredFromCache_ = true;

    // onProgress, which the view config has declared since it was written and nothing has
    // ever emitted. Only for the real image and only for a remote one - a placeholder is
    // not what the app is waiting on, and a data: uri or a file has no transfer to report.
    ImageLoader::ProgressCallback progress;
    if (!isDefault) {
        progress = [this](qint64 loaded, qint64 total) {
            if (const auto *events = imageEmitter()) {
                // total is -1 until the server sends a Content-Length, and a fraction of an
                // unknown quantity is not a number to hand to an app.
                const double fraction =
                        total > 0 ? static_cast<double>(loaded) / static_cast<double>(total) : 0.0;
                events->onProgress(fraction, loaded, total);
            }
        };
    }

    ImageLoader::instance().load(
            request, this,
            [this, wanted, wantedUri, isDefault](const QImage &image) {
        if (isDefault) {
            // A placeholder that arrives after the real image is not worth showing.
            if (wantedUri != placeholderUri_ || !image_.isNull()) {
                return;
            }
            placeholderImage_ = image;
            imageDirty_ = true;
            update();
            return;
        }
        // A later source may have been set while this one was in flight; the last one
        // asked for is the one shown.
        if (wanted != requestKey_) {
            return;
        }
        const auto *events = imageEmitter();
        if (image.isNull()) {
            if (events != nullptr) {
                ImageErrorInfo error;
                error.error = "could not load " + wantedUri;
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
            source.uri = wantedUri;
            source.size = {static_cast<Float>(image.width()),
                           static_cast<Float>(image.height())};
            // ImageEventEmitter multiplies size by scale before handing it to JavaScript
            // (ImageEventEmitter.cpp:19-20), and ImageSource's default scale is THREE
            // (imagemanager/primitives.h:29). Left alone, onLoad reported every image as
            // three times its real size - so `e.nativeEvent.source.width` was a number no
            // layout could use. These are decoded pixels, which is 1x by definition.
            source.scale = 1;
            events->onLoad(source);
            events->onLoadEnd();
        }
    }, std::move(progress));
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
        case ImageResizeMode::None: {
            // The image at its own size, top-left, cropped by the box rather than fitted
            // into it - UIViewContentModeTopLeft, which is what RCTResizeMode maps "none"
            // to (Libraries/Image/RCTResizeMode.h:16) and what objectFit: none means in
            // CSS. Android differs here: ScaleTypeStartInside shrinks an oversized image
            // to fit, and this platform follows iOS because its view config does.
            //
            // Cropping is expressed as a source rectangle, not by drawing outside the
            // item: the picture is its own node and would otherwise paint straight over
            // whatever the overflow is meant to hide.
            const qreal width = std::min<qreal>(shown_.width(), bounds.width());
            const qreal height = std::min<qreal>(shown_.height(), bounds.height());
            target = QRectF(bounds.x(), bounds.y(), width, height);
            source = QRectF(0, 0, width, height);
            break;
        }
        case ImageResizeMode::Repeat:
            // Handled in buildQuads, which tiles. Reaching here means the tiling was
            // declined as too fine to be worth thousands of quads, and a stretch is what
            // is left.
        case ImageResizeMode::Stretch:
            break;
    }
}

void WebOSImageView::buildQuads(std::vector<ImageQuad> &quads) const {
    quads.clear();

    const QRectF bounds = boundingRect();
    if (shown_.isNull() || bounds.isEmpty()) {
        return;
    }
    const qreal imageWidth = shown_.width();
    const qreal imageHeight = shown_.height();

    if (wantsNineSlice(capInsets_)) {
        // capInsets: the four numbers say how much of each edge of the IMAGE is a border
        // that must not stretch. Corners are drawn at their own size, the edges stretch
        // along one axis, and the middle stretches both - the same nine quads UIImage's
        // resizableImageWithCapInsets produces, and what makes one rounded-rectangle png
        // usable as a button of any width.
        //
        // resizeMode is deliberately ignored while this is set, as it is on iOS: a
        // nine-slice already says exactly how every pixel maps.
        qreal left = std::max<qreal>(0, capInsets_.left);
        qreal right = std::max<qreal>(0, capInsets_.right);
        qreal top = std::max<qreal>(0, capInsets_.top);
        qreal bottom = std::max<qreal>(0, capInsets_.bottom);
        // Insets that overlap in the source would give the middle a negative size. Scale
        // the pair down together so their ratio survives.
        if (left + right > imageWidth && left + right > 0) {
            const qreal shrink = imageWidth / (left + right);
            left *= shrink;
            right *= shrink;
        }
        if (top + bottom > imageHeight && top + bottom > 0) {
            const qreal shrink = imageHeight / (top + bottom);
            top *= shrink;
            bottom *= shrink;
        }
        // And the same again against the item, which may be narrower than its own borders.
        qreal leftT = left;
        qreal rightT = right;
        qreal topT = top;
        qreal bottomT = bottom;
        if (leftT + rightT > bounds.width() && leftT + rightT > 0) {
            const qreal shrink = bounds.width() / (leftT + rightT);
            leftT *= shrink;
            rightT *= shrink;
        }
        if (topT + bottomT > bounds.height() && topT + bottomT > 0) {
            const qreal shrink = bounds.height() / (topT + bottomT);
            topT *= shrink;
            bottomT *= shrink;
        }

        const qreal sourceX[4] = {0, left, imageWidth - right, imageWidth};
        const qreal sourceY[4] = {0, top, imageHeight - bottom, imageHeight};
        const qreal targetX[4] = {bounds.x(), bounds.x() + leftT, bounds.right() - rightT,
                                  bounds.right()};
        const qreal targetY[4] = {bounds.y(), bounds.y() + topT, bounds.bottom() - bottomT,
                                  bounds.bottom()};
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 3; ++column) {
                QRectF source(sourceX[column], sourceY[row],
                              sourceX[column + 1] - sourceX[column],
                              sourceY[row + 1] - sourceY[row]);
                // Half a texel off every INTERIOR edge. The middle of a nine-slice is
                // magnified enormously - four source pixels across a hundred - and a linear
                // sample taken exactly on the boundary between the middle and the border
                // mixes the two, which drew the 4px magenta border of the example image as
                // a ten-pixel glow. The outer edges are left alone: nothing lies beyond
                // them to bleed in, and pulling them in would crop the border.
                if (column > 0) {
                    source.setLeft(source.left() + 0.5);
                }
                if (column < 2) {
                    source.setRight(source.right() - 0.5);
                }
                if (row > 0) {
                    source.setTop(source.top() + 0.5);
                }
                if (row < 2) {
                    source.setBottom(source.bottom() - 0.5);
                }
                const QRectF target(targetX[column], targetY[row],
                                    targetX[column + 1] - targetX[column],
                                    targetY[row + 1] - targetY[row]);
                // A zero-width column is a border of zero, which is not a quad.
                if (source.width() <= 0 || source.height() <= 0 || target.width() <= 0 ||
                    target.height() <= 0) {
                    continue;
                }
                quads.push_back({target, source});
            }
        }
        return;
    }

    if (resizeMode_ == ImageResizeMode::Repeat) {
        // resizeMode "repeat" tiles the image at its own size, shrinking it first if it
        // does not fit - ScaleTypeStartInside on Android, and the same on iOS.
        //
        // Tiled as GEOMETRY rather than with GL_REPEAT, because GLES 2 does not support a
        // repeating wrap mode on a non-power-of-two texture and artwork is never a power
        // of two. One quad per tile, clipped at the right and bottom edges by taking less
        // of the source, which is exactly what a wrap mode would have done in hardware.
        const qreal fit = std::min<qreal>(1.0, std::min(bounds.width() / imageWidth,
                                                        bounds.height() / imageHeight));
        const qreal tileWidth = imageWidth * fit;
        const qreal tileHeight = imageHeight * fit;
        if (tileWidth > 0 && tileHeight > 0) {
            const qint64 columns =
                    static_cast<qint64>(std::ceil(bounds.width() / tileWidth));
            const qint64 rows = static_cast<qint64>(std::ceil(bounds.height() / tileHeight));
            // A 4x4 icon across a 1920x1080 screen is 130 000 tiles, which is not a draw
            // call anyone wants. Past the cap the mode says so and stretches, which is what
            // it did for every image before this existed.
            constexpr qint64 kMaxTiles = 1024;
            if (columns * rows <= kMaxTiles) {
                for (qint64 row = 0; row < rows; ++row) {
                    for (qint64 column = 0; column < columns; ++column) {
                        const QRectF tile(bounds.x() + static_cast<qreal>(column) * tileWidth,
                                          bounds.y() + static_cast<qreal>(row) * tileHeight,
                                          tileWidth, tileHeight);
                        const QRectF visible = tile.intersected(bounds);
                        if (visible.width() <= 0 || visible.height() <= 0) {
                            continue;
                        }
                        quads.push_back({visible,
                                         QRectF((visible.x() - tile.x()) / fit,
                                                (visible.y() - tile.y()) / fit,
                                                visible.width() / fit, visible.height() / fit)});
                    }
                }
                return;
            }
            static bool warned = false;
            if (!warned) {
                warned = true;
                LOG(WARNING) << "[image] resizeMode \"repeat\": "
                             << static_cast<long long>(columns) << "x"
                             << static_cast<long long>(rows) << " tiles of " << tileWidth
                             << "x" << tileHeight
                             << " is past the 1024-tile cap, stretching instead";
            }
        }
    }

    QRectF target;
    QRectF source;
    computeGeometry(target, source);
    quads.push_back({target, source});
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
        // Triangles rather than a strip, and sized per draw: one quad is six vertices
        // instead of four, which is the price of the modes that need MORE than one quad -
        // a nine-slice from capInsets, a grid from resizeMode "repeat". A strip cannot
        // express either without degenerate triangles between the pieces.
        auto *geometry = new QSGGeometry(maskedAttributes(), 6);
        geometry->setDrawingMode(QSGGeometry::DrawTriangles);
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

    std::vector<ImageQuad> quads;
    buildQuads(quads);

    QSGGeometry *geometry = imageNode_->geometry();
    const int needed = static_cast<int>(quads.size()) * 6;
    if (geometry->vertexCount() != needed) {
        // Reallocating drops whatever was in the buffer, so every vertex is written below
        // before the node is marked dirty.
        geometry->allocate(needed);
    }

    // Texture coordinates are the source rectangle scaled into 0..1. Against the image's
    // own size, not the texture's: a blurred image is drawn from a smaller target than it
    // was decoded into, and `source` is in image pixels either way.
    const QSize imageSize = shown_.size();
    auto *vertices = static_cast<MaskedVertex *>(geometry->vertexData());
    int vertex = 0;
    for (const ImageQuad &quad : quads) {
        QRectF uv(0, 0, 1, 1);
        if (!imageSize.isEmpty()) {
            uv = QRectF(quad.source.x() / imageSize.width(),
                        quad.source.y() / imageSize.height(),
                        quad.source.width() / imageSize.width(),
                        quad.source.height() / imageSize.height());
        }
        const QPointF corners[4] = {quad.target.topLeft(), quad.target.topRight(),
                                    quad.target.bottomLeft(), quad.target.bottomRight()};
        const QPointF uvs[4] = {uv.topLeft(), uv.topRight(), uv.bottomLeft(),
                                uv.bottomRight()};
        // Two triangles per quad, in the winding the strip used to produce.
        static const int kOrder[6] = {0, 1, 2, 2, 1, 3};
        for (const int corner : kOrder) {
            vertices[vertex++].set(static_cast<float>(corners[corner].x()),
                                   static_cast<float>(corners[corner].y()),
                                   static_cast<float>(uvs[corner].x()),
                                   static_cast<float>(uvs[corner].y()));
        }
    }
    imageNode_->markDirty(QSGNode::DirtyGeometry);
    return root;
}

}  // namespace facebook::react::webos
