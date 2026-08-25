#include "WebOSTextView.h"

#include "TextSupport.h"

#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QTextLayout>
#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGSimpleTextureNode>

#include <memory>

namespace facebook::react::webos {

WebOSTextView::WebOSTextView(QQuickItem *parent) : WebOSView(parent) {}

void WebOSTextView::setParagraph(const AttributedString &attributedString,
                                 const ParagraphAttributes &paragraphAttributes) {
    attributedString_ = attributedString;
    paragraphAttributes_ = paragraphAttributes;
    textDirty_ = true;
    update();
}

void WebOSTextView::geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) {
    WebOSView::geometryChanged(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        // The glyphs are a texture the size of the item, so a resize invalidates them.
        textDirty_ = true;
        update();
    }
}

QSGNode *WebOSTextView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) {
    // The base class owns the background; the text is a child of it, so the box paints
    // first and the glyphs land on top.
    QSGNode *boxNode = WebOSView::updatePaintNode(oldNode, data);
    if (boxNode == nullptr) {
        return nullptr;
    }

    auto *textureNode = static_cast<QSGSimpleTextureNode *>(boxNode->firstChild());
    const bool hasText = !attributedString_.isEmpty() && width() > 0 && height() > 0;
    if (!hasText) {
        if (textureNode != nullptr) {
            boxNode->removeChildNode(textureNode);
            delete textureNode;
        }
        return boxNode;
    }

    if (textureNode == nullptr) {
        textureNode = new QSGSimpleTextureNode();
        textureNode->setOwnsTexture(true);
        boxNode->appendChildNode(textureNode);
        textDirty_ = true;
    }

    if (textDirty_) {
        // Painted into an image and uploaded, rather than built as glyph nodes: QQuickText
        // does the latter through QtQuick's private headers, and this port compiles
        // against public API only so it keeps working across the Qt versions TVs ship.
        QImage image(static_cast<int>(width()), static_cast<int>(height()),
                     QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);

        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        QTextLayout layout(toQString(attributedString_));
        layout.setFont(fontFor(attributedString_.getFragments().front().textAttributes));
        layout.setFormats(formatsFor(attributedString_));
        layoutText(layout, width(), paragraphAttributes_.maximumNumberOfLines);
        layout.draw(&painter, QPointF(0, 0));
        painter.end();

        textureNode->setTexture(window()->createTextureFromImage(image));
        textDirty_ = false;
    }

    textureNode->setRect(boundingRect());
    return boxNode;
}

}  // namespace facebook::react::webos
