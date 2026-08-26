#include "WebOSImageView.h"

#include "ImageLoader.h"

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QString>
#include <QtCore/QUrl>
#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGSimpleTextureNode>

#include <cstdio>

namespace facebook::react::webos {

WebOSImageView::WebOSImageView(QQuickItem *parent) : WebOSView(parent) {}

void WebOSImageView::applyImageProps(const ImageProps &props) {
    resizeMode_ = props.resizeMode;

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
        imageNode_->setTexture(window()->createTextureFromImage(image_));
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
