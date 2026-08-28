#include "WebOSTextView.h"

#include <react/renderer/components/text/ParagraphEventEmitter.h>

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

// Per line: the text, its frame, and the font metrics a caller needs to align to a
// baseline. React Native's own <Text> uses these to place adornments over wrapped text.
LinesMeasurements WebOSTextView::metricsFor(const QTextLayout &layout) const {
    LinesMeasurements lines;
    const QFontMetricsF metrics(layout.font());
    lines.reserve(layout.lineCount());
    for (int i = 0; i < layout.lineCount(); ++i) {
        const QTextLine line = layout.lineAt(i);
        const QString text = layout.text().mid(line.textStart(), line.textLength());
        lines.emplace_back(
                text.toStdString(),
                Rect{{static_cast<Float>(line.x()), static_cast<Float>(line.y())},
                     {static_cast<Float>(line.naturalTextWidth()),
                      static_cast<Float>(line.height())}},
                static_cast<Float>(metrics.descent()),
                // The bounding height of a capital, rather than QFontMetricsF::capHeight()
                // which arrived in Qt 5.8 and is missing on webOS 2.2.3 through 4.10.0.
                // It is a measurement rather than an approximation, so the number is the
                // same one.
                static_cast<Float>(metrics.boundingRect(QLatin1Char('H')).height()),
                static_cast<Float>(metrics.ascent()),
                static_cast<Float>(metrics.xHeight()));
    }
    return lines;
}

void WebOSTextView::emitTextLayout(const QTextLayout &, const LinesMeasurements &lines) {
    if (lines == lastLines_) {
        return;  // the emitter dedupes too, but this saves building the payload
    }
    lastLines_ = lines;
    if (auto emitter = std::dynamic_pointer_cast<const ParagraphEventEmitter>(eventEmitter())) {
        emitter->onTextLayout(lines);
    }
}

QSGNode *WebOSTextView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) {
    // The base class owns the background and the focus ring; the glyphs go between them.
    QSGNode *root = WebOSView::updatePaintNode(oldNode, data);
    if (nodeWasRebuilt()) {
        textureNode_ = nullptr;
        material_ = nullptr;
    }

    const bool hasText = !attributedString_.isEmpty() && width() > 0 && height() > 0;
    if (!hasText) {
        if (textureNode_ != nullptr) {
            root->removeChildNode(textureNode_);
            delete textureNode_;
            textureNode_ = nullptr;
        }
        return root;
    }

    if (textureNode_ == nullptr) {
        textureNode_ = new QSGGeometryNode();
        auto *geometry = new QSGGeometry(maskedAttributes(), 4);
        geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);
        textureNode_->setGeometry(geometry);
        textureNode_->setFlag(QSGNode::OwnsGeometry, true);
        material_ = new WebOSImageMaterial();
        textureNode_->setMaterial(material_);
        textureNode_->setFlag(QSGNode::OwnsMaterial, true);
        insertContentNode(root, textureNode_);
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
        applyFormats(layout, attributedString_);
        const auto &attributes = attributedString_.getFragments().front().textAttributes;
        layoutText(layout, width(), paragraphAttributes_.maximumNumberOfLines,
                   attributes.alignment.value_or(TextAlignment::Natural));
        layout.draw(&painter, QPointF(0, 0));
        painter.end();

        // onTextLayout, from the layout that was just painted rather than a second one -
        // the two could disagree about wrapping, and a component that positions itself from
        // these numbers would then be positioning against something invisible.
        emitTextLayout(layout, metricsFor(layout));

        // Owned by the MATERIAL, not by this item. The item is destroyed on the GUI
        // thread; its node is deleted later, by the scene graph, on the render thread. A
        // texture owned here was therefore freed while a batch was still queued to draw
        // it, and the renderer called bind() on a dangling pointer. Since the node owns
        // the material, a texture the material owns dies with the node instead - in the
        // right order and on the right thread.
        material_->setOwnedTexture(window()->createTextureFromImage(image));
        material_->setTexture(material_->ownedTexture());
        textDirty_ = false;
    }

    material_->setColorFilter(colorFilter());
    RoundedRect ancestor;
    material_->setClip(effectiveClip(ancestor), ancestor);
    textureNode_->markDirty(QSGNode::DirtyMaterial);

    const QRectF box = boundingRect();
    auto *vertices = static_cast<MaskedVertex *>(textureNode_->geometry()->vertexData());
    vertices[0].set(static_cast<float>(box.left()), static_cast<float>(box.top()), 0, 0);
    vertices[1].set(static_cast<float>(box.right()), static_cast<float>(box.top()), 1, 0);
    vertices[2].set(static_cast<float>(box.left()), static_cast<float>(box.bottom()), 0, 1);
    vertices[3].set(static_cast<float>(box.right()), static_cast<float>(box.bottom()), 1, 1);
    textureNode_->markDirty(QSGNode::DirtyGeometry);
    return root;
}

}  // namespace facebook::react::webos
