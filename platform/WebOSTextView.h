/*
 * A mounted <Text>, as a QQuickItem.
 *
 * Fabric has already measured the paragraph - TextLayoutManager.cpp did it, with the same
 * QTextLayout this paints with - so this item's job is only to draw what was measured, at
 * the size it was given.
 *
 * Glyphs reach the scene graph as a texture: the text is painted into a QImage with
 * QPainter and uploaded. QQuickText does this with real glyph nodes, but those live behind
 * QtQuick's private headers, and this port compiles against public API only so that it
 * keeps working across the Qt versions the TVs actually ship.
 */
#pragma once

#include "WebOSView.h"

#include "WebOSImageMaterial.h"
#include "WebOSBlurPass.h"

#include <QtQuick/QSGGeometryNode>

#include <memory>

#include <QtGui/QImage>
#include <QtGui/QTextLayout>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/textlayoutmanager/TextMeasureCache.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>

namespace facebook::react::webos {

// Derives from WebOSView because a <Text> is a box that happens to contain glyphs: it has
// layout, opacity and a background colour like any other view. The base class draws the
// box; this adds the glyphs on top, as a child node.
class WebOSTextView : public WebOSView {
public:

protected:
    // Never, and it is not an optimisation. React Native gives <Text> overflow: hidden, so
    // the base class turned Qt's scissor on - and the scissor takes the whole item subtree,
    // including the shadow node, which is drawn on a quad deliberately padded past the
    // item's edge. The visible result was a text shadow cut off square at the glyph box: a
    // white glow that stopped dead at the last letter, and an offset shadow that vanished
    // on the side it moved towards.
    //
    // Turning it off loses nothing, because the clip had nothing to do here anyway: the
    // glyphs are painted into an image of exactly width() x height() and drawn on a quad of
    // exactly boundingRect(), so text cannot leave its bounds whether the scissor is on or
    // off. The one thing it did clip was the one thing that is supposed to escape.
    bool wantsItemClip() const override { return false; }

public:
    explicit WebOSTextView(QQuickItem *parent = nullptr);

    void setParagraph(const AttributedString &attributedString,
                      const ParagraphAttributes &paragraphAttributes);

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;
    void geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    // The per-line frames React Native reports through onTextLayout.
    LinesMeasurements metricsFor(const QTextLayout &layout) const;
    void emitTextLayout(const QTextLayout &layout, const LinesMeasurements &lines);
    LinesMeasurements lastLines_;

    AttributedString attributedString_;
    ParagraphAttributes paragraphAttributes_;
    bool textDirty_{true};
    // See WebOSView::focusRing_ for why this is held rather than looked up.
    // A geometry node with the masking material rather than QSGSimpleTextureNode: a
    // label inside a rounded clipping ancestor has to be cut by that shape, and the
    // simple node's material has nowhere to put a mask.
    QSGGeometryNode *textureNode_{nullptr};
    WebOSImageMaterial *material_{nullptr};

    // textShadow*, as its own node UNDER the glyphs.
    //
    // It cannot be part of the glyph image: the shadow is blurred and the text on top of it
    // is not, and one texture cannot be both. It cannot be a QTextCharFormat either - Qt
    // has no shadow there - so the layout is painted a second time, recoloured, blurred by
    // the same separable pass <Image blurRadius> uses, and drawn beneath.
    //
    // The shadow reaches OUTSIDE the item: an offset of 2 with a radius of 12 lands twelve
    // pixels past every edge, and a texture the size of the item would cut it off square.
    // Hence a padded image and a node whose geometry is the padded rectangle.
    QSGGeometryNode *shadowNode_{nullptr};
    WebOSImageMaterial *shadowMaterial_{nullptr};
    WebOSBlurPass shadowBlur_;
    QColor textShadowColor_{Qt::transparent};
    QPointF textShadowOffset_;
    qreal textShadowRadius_{0};
    int shadowPadding_{0};
    // Handed from the raster block to the node block below it, both inside updatePaintNode.
    QImage shadowImageForUpload_;
};

}  // namespace facebook::react::webos
