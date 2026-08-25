/**
 * The base view config for webOS - the validAttributes and event types every host
 * component inherits.
 *
 * Same self-import shape as Platform: BaseViewConfig.js is `export default from
 * './BaseViewConfig'`, resolved per platform, so without a .webos.js it is undefined and
 * createViewConfig() dies reading `.bubblingEventTypes` of it.
 *
 * For now this borrows Android's, which is the closer of the two: RN's cross-platform C++
 * BaseViewProps - what our Fabric build actually parses - lines up with the Android
 * attribute set far better than with the iOS one.
 *
 * TODO: replace with a webOS-specific config once the platform has components of its own.
 * The pieces to revisit are the Android-only attributes (elevation, renderToHardwareTextureAndroid,
 * needsOffscreenAlphaCompositing) and anything touch-related, since a TV's input is a
 * remote control rather than fingers.
 */
export {default} from 'react-native/Libraries/NativeComponent/BaseViewConfig.android';
