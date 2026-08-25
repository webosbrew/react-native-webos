/*
 * A mounted React Native view, as a QQuickItem.
 *
 * Fabric hands a platform a tree of shadow views and a list of mutations; this is what one
 * of those views becomes on webOS. There is no QML engine involved and no QML file to
 * load: Qt Quick's item tree and scene graph are C++ APIs, and `Rectangle` is only a QML
 * name for what `updatePaintNode` does below. That matters here because every TV already
 * has Qt - LSM, the surface manager, is itself a Qt Quick compositor - so the renderer
 * costs nothing to ship, while Skia would add 15 MB to a 12-14 MB package.
 *
 * Deliberately not a Q_OBJECT: this class has no signals, slots or properties, so moc has
 * nothing to generate. Avoiding it also avoids the question of whether the NDK's moc (5.15)
 * writes a meta-object revision the TV's Qt (5.12.3 on webOS 6.5) can still read.
 */
#pragma once

#include <QtQuick/QQuickItem>

#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/core/LayoutMetrics.h>

namespace facebook::react::webos {

class WebOSView : public QQuickItem {
public:
    explicit WebOSView(QQuickItem *parent = nullptr);

    // The two halves of a ShadowView: where it goes, and what it looks like.
    void applyLayoutMetrics(const LayoutMetrics &layoutMetrics);
    void applyProps(const ViewProps &props);

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

private:
    QColor backgroundColor_{Qt::transparent};
    bool backgroundDirty_{true};
};

}  // namespace facebook::react::webos
