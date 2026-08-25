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

#include <QtQuick/QSGSimpleTextureNode>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>

namespace facebook::react::webos {

// Derives from WebOSView because a <Text> is a box that happens to contain glyphs: it has
// layout, opacity and a background colour like any other view. The base class draws the
// box; this adds the glyphs on top, as a child node.
class WebOSTextView : public WebOSView {
public:
    explicit WebOSTextView(QQuickItem *parent = nullptr);

    void setParagraph(const AttributedString &attributedString,
                      const ParagraphAttributes &paragraphAttributes);

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;
    void geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    AttributedString attributedString_;
    ParagraphAttributes paragraphAttributes_;
    bool textDirty_{true};
    // See WebOSView::focusRing_ for why this is held rather than looked up.
    QSGSimpleTextureNode *textureNode_{nullptr};
};

}  // namespace facebook::react::webos
