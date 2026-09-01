#include "WebOSTextView.h"

#include <react/renderer/components/text/ParagraphEventEmitter.h>

#include "TextSupport.h"

#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QTextLayout>
#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGSimpleTextureNode>

#include <cmath>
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
        shadowNode_ = nullptr;
        shadowMaterial_ = nullptr;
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
        // The item's own height is the box adjustsFontSizeToFit has to fit into, and it is
        // a real one here rather than the constraint TextMeasure passes: this is the frame
        // Yoga produced. For a <Text> with a fixed width and height it is the ONLY place the
        // fit can happen, since Yoga answers such a node itself and never calls the measure
        // function. When the height came from measuring instead, the same pass ran there and
        // reached the same size, which is what keeps the glyphs the size they were measured.
        layoutText(layout, width(), paragraphAttributes_.maximumNumberOfLines,
                   attributes.alignment.value_or(TextAlignment::Natural),
                   lineHeightOf(attributedString_), paragraphAttributes_.ellipsizeMode,
                   fontFitFor(paragraphAttributes_, height()));
        layout.draw(&painter, QPointF(0, 0));
        painter.end();

        // The shadow, from the SAME layout - a second QTextLayout could wrap differently
        // and the shadow would then be under text that is not there.
        //
        // textShadowRadius is a blur radius on both platforms that define it, so it goes
        // to the blur pass unchanged; the padding is what keeps the result from being cut
        // off at the item's edge.
        textShadowColor_ = Qt::transparent;
        textShadowRadius_ = 0;
        textShadowOffset_ = QPointF();
        shadowPadding_ = 0;
        if (attributes.textShadowColor) {
            const auto shadow = colorComponentsFromColor(attributes.textShadowColor);
            const qreal radius = std::isnan(attributes.textShadowRadius)
                                         ? 0.0
                                         : static_cast<qreal>(attributes.textShadowRadius);
            const QPointF offset =
                    attributes.textShadowOffset
                            ? QPointF(attributes.textShadowOffset->width,
                                      attributes.textShadowOffset->height)
                            : QPointF();
            if (shadow.alpha > 0) {
                textShadowColor_ = QColor::fromRgbF(shadow.red, shadow.green, shadow.blue,
                                                    shadow.alpha);
                textShadowRadius_ = radius;
                textShadowOffset_ = offset;
                shadowPadding_ = static_cast<int>(std::ceil(
                        radius * 2 + std::max(std::abs(offset.x()), std::abs(offset.y()))));
            }
        }

        if (textShadowColor_.alpha() > 0) {
            QImage shadowImage(static_cast<int>(width()) + shadowPadding_ * 2,
                               static_cast<int>(height()) + shadowPadding_ * 2,
                               QImage::Format_ARGB32_Premultiplied);
            shadowImage.fill(Qt::transparent);
            QPainter shadowPainter(&shadowImage);
            shadowPainter.setRenderHint(QPainter::Antialiasing, true);
            shadowPainter.setRenderHint(QPainter::TextAntialiasing, true);
            layout.draw(&shadowPainter, QPointF(shadowPadding_, shadowPadding_));
            // Recoloured in one composition rather than by walking pixels: SourceIn keeps
            // the glyph coverage and replaces the colour, which is exactly what a shadow
            // of this text is.
            shadowPainter.setCompositionMode(QPainter::CompositionMode_SourceIn);
            shadowPainter.fillRect(shadowImage.rect(), textShadowColor_);
            shadowPainter.end();
            shadowImageForUpload_ = shadowImage;
        } else {
            shadowImageForUpload_ = QImage();
        }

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

    // The shadow node, kept in step with the glyph node above it. Created only when there
    // is a shadow to draw, and torn down when a prop change removes one, so an app that
    // never sets textShadow pays nothing.
    if (textShadowColor_.alpha() > 0) {
        if (shadowNode_ == nullptr) {
            shadowNode_ = new WebOSTextShadowNode();
            auto *geometry = new QSGGeometry(maskedAttributes(), 4);
            geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);
            shadowNode_->setGeometry(geometry);
            shadowNode_->setFlag(QSGNode::OwnsGeometry, true);
            shadowMaterial_ = new WebOSImageMaterial();
            shadowNode_->setMaterial(shadowMaterial_);
            shadowNode_->setFlag(QSGNode::OwnsMaterial, true);
            insertContentNode(root, shadowNode_);
        }
        // BEFORE the glyphs, every frame: insertContentNode appends, and a shadow drawn
        // after the text it belongs to would sit on top of it.
        if (shadowNode_->parent() == root && textureNode_->parent() == root) {
            root->removeChildNode(shadowNode_);
            root->insertChildNodeBefore(shadowNode_, textureNode_);
        }
        if (!shadowImageForUpload_.isNull()) {
            shadowMaterial_->setOwnedTexture(
                    window()->createTextureFromImage(shadowImageForUpload_));
            shadowNode_->blur.invalidate();
            shadowImageForUpload_ = QImage();
        }
        // Unconditionally, radius or no radius - that is issue #48. apply() releases its
        // framebuffers itself when the radius reaches zero (WebOSBlurPass.cpp:186-190), and
        // guarding the CALL on the radius is what made that path unreachable: a shadow
        // animated from radius 14 down to 0 simply stopped calling apply(), and two RGBA
        // render targets stayed allocated for the life of the node. Letting the zero
        // through is also what puts the material back on the unblurred texture; the old
        // shape left setTexture() pointing at a stale blur result on the way down.
        //
        // Borrowed, and safe to borrow: the pass hangs off the node (see
        // WebOSTextShadowNode), so its result and the framebuffer behind it live exactly as
        // long as the node that draws them.
        QSGTexture *drawn = shadowMaterial_->ownedTexture();
        if (QSGTexture *blurred =
                    shadowNode_->blur.apply(window(), drawn, textShadowRadius_)) {
            drawn = blurred;
        }
        shadowMaterial_->setTexture(drawn);
        shadowMaterial_->setColorFilter(colorFilter());
        RoundedRect shadowAncestor;
        shadowMaterial_->setClip(effectiveClip(shadowAncestor), shadowAncestor);
        shadowNode_->markDirty(QSGNode::DirtyMaterial);

        const QRectF shadowBox = boundingRect()
                                         .adjusted(-shadowPadding_, -shadowPadding_,
                                                   shadowPadding_, shadowPadding_)
                                         .translated(textShadowOffset_);
        auto *sv = static_cast<MaskedVertex *>(shadowNode_->geometry()->vertexData());
        sv[0].set(static_cast<float>(shadowBox.left()), static_cast<float>(shadowBox.top()), 0, 0);
        sv[1].set(static_cast<float>(shadowBox.right()), static_cast<float>(shadowBox.top()), 1, 0);
        sv[2].set(static_cast<float>(shadowBox.left()), static_cast<float>(shadowBox.bottom()), 0, 1);
        sv[3].set(static_cast<float>(shadowBox.right()), static_cast<float>(shadowBox.bottom()), 1, 1);
        shadowNode_->markDirty(QSGNode::DirtyGeometry);
    } else if (shadowNode_ != nullptr) {
        root->removeChildNode(shadowNode_);
        delete shadowNode_;
        shadowNode_ = nullptr;
        shadowMaterial_ = nullptr;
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
