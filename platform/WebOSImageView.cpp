#include "WebOSImageView.h"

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

namespace {

QImage loadImage(const std::string &uri) {
    const QString source = QString::fromStdString(uri);

    // Inline data, which is how a small asset ends up in a bundle with no files beside it.
    if (source.startsWith(QLatin1String("data:"))) {
        const int comma = source.indexOf(QLatin1Char(','));
        if (comma < 0) {
            return {};
        }
        const QByteArray payload =
                QByteArray::fromBase64(source.mid(comma + 1).toLatin1());
        QImage image;
        image.loadFromData(payload);
        return image;
    }

    QString path = source;
    if (source.startsWith(QLatin1String("file://"))) {
        path = QUrl(source).toLocalFile();
    } else if (source.startsWith(QLatin1String("http://")) ||
               source.startsWith(QLatin1String("https://"))) {
        // Deliberately not fetched here: a network image has to be loaded off the thread
        // that draws, and that is a piece of work this platform has not done yet.
        fprintf(stderr, "[image] remote images are not supported yet: %s\n", uri.c_str());
        return {};
    }

    if (QFileInfo(path).isRelative()) {
        path = QDir(QCoreApplication::applicationDirPath()).filePath(path);
    }

    QImage image(path);
    if (image.isNull()) {
        fprintf(stderr, "[image] could not load %s\n", qPrintable(path));
    }
    return image;
}

}  // namespace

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
    image_ = uri.empty() ? QImage() : loadImage(uri);
    imageDirty_ = true;
    update();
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
    if (oldNode == nullptr) {
        imageNode_ = nullptr;
        imageDirty_ = true;
    }
    QSGNode *boxNode = WebOSView::updatePaintNode(oldNode, data);
    if (boxNode == nullptr) {
        return nullptr;
    }

    if (image_.isNull() || width() <= 0 || height() <= 0) {
        if (imageNode_ != nullptr) {
            boxNode->removeChildNode(imageNode_);
            delete imageNode_;
            imageNode_ = nullptr;
        }
        return boxNode;
    }

    if (imageNode_ == nullptr) {
        imageNode_ = new QSGSimpleTextureNode();
        imageNode_->setOwnsTexture(true);
        imageNode_->setFiltering(QSGTexture::Linear);
        boxNode->appendChildNode(imageNode_);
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
    return boxNode;
}

}  // namespace facebook::react::webos
