/**
 * The base view config for webOS: the events and props every host component inherits.
 *
 * React Native resolves this per platform - `BaseViewConfig.js` is `export default from
 * './BaseViewConfig'`, which becomes `.android.js` or `.ios.js` - so a platform must
 * supply its own, and `createViewConfig` reads `.bubblingEventTypes` off it for every
 * component. Without one, the first <View> throws.
 *
 * Derived from what *this* platform's C++ can actually do, not from Android's:
 *
 *   events   BaseViewEventEmitter (ReactCommon/react/renderer/components/view) is
 *            cross-platform and emits exactly onLayout, onFocus, onBlur and the
 *            accessibility actions. Android's config additionally lists events that come
 *            from Android view managers which do not exist here.
 *   props    BaseViewProps, likewise cross-platform, plus ReactNativeStyleAttributes for
 *            the style side. Android's elevation, renderToHardwareTextureAndroid,
 *            needsOffscreenAlphaCompositing and nativeBackgroundAndroid are Android
 *            view-system concepts and are deliberately absent.
 *
 * A television is a focus-driven device, so onFocus and onBlur matter more here than on a
 * phone, and pointer events matter less - they are listed because the cross-platform
 * pointer path can produce them once a magic-remote cursor is wired up.
 *
 * TODO: remote-control keys, once the platform emits them. There is no React Native
 * standard for TV keys; react-native-tvos routes them through its own TV event handler.
 */
import type {PartialViewConfigWithoutName} from 'react-native/Libraries/NativeComponent/PlatformBaseViewConfig';

import ReactNativeStyleAttributes from 'react-native/Libraries/Components/View/ReactNativeStyleAttributes';
import processColor from 'react-native/Libraries/StyleSheet/processColor';

const bubblingEventTypes = {
    // BaseViewEventEmitter::onFocus / onBlur. On a TV this is the primary interaction:
    // the remote moves focus, it does not point.
    topFocus: {
        phasedRegistrationNames: {bubbled: 'onFocus', captured: 'onFocusCapture'},
    },
    topBlur: {
        phasedRegistrationNames: {bubbled: 'onBlur', captured: 'onBlurCapture'},
    },

    // Touch. React Native's press handling - Pressable, and every Touchable* - is the
    // touch responder system, so without these four an onPress never fires. On a
    // television the touches are synthetic: platform/FocusManager.cpp sends a down and an
    // up at the middle of the focused view when OK is pressed, which is what lets an app
    // written for a finger be driven by a remote.
    //
    // Leaving them out is not a quiet degradation. React throws
    // `Unsupported top level event type "topTouchStart" dispatched`, and on this platform
    // that reaches the C++ side as an unhandled error and takes the app down.
    topTouchStart: {
        phasedRegistrationNames: {bubbled: 'onTouchStart', captured: 'onTouchStartCapture'},
    },
    topTouchMove: {
        phasedRegistrationNames: {bubbled: 'onTouchMove', captured: 'onTouchMoveCapture'},
    },
    topTouchEnd: {
        phasedRegistrationNames: {bubbled: 'onTouchEnd', captured: 'onTouchEndCapture'},
    },
    topTouchCancel: {
        phasedRegistrationNames: {bubbled: 'onTouchCancel', captured: 'onTouchCancelCapture'},
    },

    // The W3C pointer set, from the cross-platform pointer event path.
    topPointerCancel: {
        phasedRegistrationNames: {bubbled: 'onPointerCancel', captured: 'onPointerCancelCapture'},
    },
    topPointerDown: {
        phasedRegistrationNames: {bubbled: 'onPointerDown', captured: 'onPointerDownCapture'},
    },
    topPointerMove: {
        phasedRegistrationNames: {bubbled: 'onPointerMove', captured: 'onPointerMoveCapture'},
    },
    topPointerUp: {
        phasedRegistrationNames: {bubbled: 'onPointerUp', captured: 'onPointerUpCapture'},
    },
    topPointerEnter: {
        phasedRegistrationNames: {bubbled: 'onPointerEnter', captured: 'onPointerEnterCapture'},
        skipBubbling: true,
    },
    topPointerLeave: {
        phasedRegistrationNames: {bubbled: 'onPointerLeave', captured: 'onPointerLeaveCapture'},
        skipBubbling: true,
    },
    topPointerOver: {
        phasedRegistrationNames: {bubbled: 'onPointerOver', captured: 'onPointerOverCapture'},
    },
    topPointerOut: {
        phasedRegistrationNames: {bubbled: 'onPointerOut', captured: 'onPointerOutCapture'},
    },
};

const directEventTypes = {
    // Scrolling. <FlatList> is JavaScript over <ScrollView>, and it decides which rows
    // exist from onScroll and onLayout - so without these a long list renders its first
    // screenful and then nothing, however far the viewer scrolls.
    topScroll: {registrationName: 'onScroll'},
    topScrollBeginDrag: {registrationName: 'onScrollBeginDrag'},
    topScrollEndDrag: {registrationName: 'onScrollEndDrag'},
    topMomentumScrollBegin: {registrationName: 'onMomentumScrollBegin'},
    topMomentumScrollEnd: {registrationName: 'onMomentumScrollEnd'},
    topContentSizeChange: {registrationName: 'onContentSizeChange'},

    // BaseViewEventEmitter::onLayout, and the accessibility actions beside it.
    topLayout: {registrationName: 'onLayout'},
    topAccessibilityAction: {registrationName: 'onAccessibilityAction'},
    topAccessibilityTap: {registrationName: 'onAccessibilityTap'},
    topAccessibilityEscape: {registrationName: 'onAccessibilityEscape'},
};

const validAttributes = {
    // Nested, not spread: `style` is one prop whose value is an object, and React walks
    // this map to diff it. Spreading the style keys at the top level leaves `style` itself
    // without an entry, and React drops the whole prop - every view then arrives in C++
    // with no width, height or colour, and Yoga lays out a stack of zero-height boxes.
    style: ReactNativeStyleAttributes,

    // BaseViewProps, in the order that header declares them.
    accessible: true,
    accessibilityActions: true,
    accessibilityHint: true,
    accessibilityLanguage: true,
    accessibilityLabel: true,
    accessibilityLabelledBy: true,
    accessibilityLiveRegion: true,
    accessibilityRole: true,
    accessibilityState: true,
    accessibilityValue: true,
    accessibilityViewIsModal: true,
    accessibilityElementsHidden: true,
    importantForAccessibility: true,
    role: true,

    nativeID: true,
    testID: true,

    opacity: true,
    backgroundColor: {process: processColor},
    transform: true,
    transformOrigin: true,
    zIndex: true,

    pointerEvents: true,
    // hitSlop is a prop rather than a style, so it needs an entry of its own - the outline
    // properties do not, because they arrive through ReactNativeStyleAttributes with the
    // rest of `style`. Absent from this list means absent from C++ entirely.
    hitSlop: true,
    removeClippedSubviews: true,
    collapsable: true,
    collapsableChildren: true,

    onLayout: true,
    onFocus: true,
    onTouchStart: true,
    onTouchMove: true,
    onTouchEnd: true,
    onTouchCancel: true,
    onScroll: true,
    onContentSizeChange: true,
    onBlur: true,
    onPointerEnter: true,
    onPointerLeave: true,
    onPointerMove: true,
    onPointerDown: true,
    onPointerUp: true,
    onPointerCancel: true,
    onPointerOver: true,
    onPointerOut: true,

    // The TV props react-native-tvos adds to BaseViewProps behind Apple's TARGET_OS_TV,
    // which cmake/flags.cmake defines so the C++ half of them exists. Both halves are
    // needed and neither is sufficient: js/setup.js declares view configs STATIC, so
    // nothing ever asks the native side what a <View> accepts, and a prop missing from
    // this map is dropped in JavaScript before it reaches the shadow tree - silently,
    // with no warning at all. That is how fadeDuration was a no-op on <Image> until it
    // was noticed by accident, and it is the failure this list exists to prevent.
    //
    // Copied from the fork's Libraries/NativeComponent/TVViewConfig.js rather than
    // imported from it, because stock react-native does not ship that module and Metro
    // resolves imports when it bundles: importing it would turn a missing TV feature into
    // a bundle that does not build for anyone still on stock react-native. Listing a prop
    // the native side does not parse costs nothing - C++ ignores what it does not know.
    //
    // nextFocus* take a native view TAG, the way android:nextFocusUp does, not a
    // direction or a coordinate. nextFocusForward is listed by the fork's own config but
    // has no counterpart in the C++ props, so it is accepted here and goes nowhere.
    // Android's shadow prop. Named here for the same reason as the TV props above: the
    // view config is static, so anything absent from this map is dropped in JavaScript and
    // never reaches C++ - which is exactly how it went missing before.
    elevation: true,
    isTVSelectable: true,
    hasTVPreferredFocus: true,
    tvParallaxProperties: true,
    tvFocusable: true,
    destinations: true,
    enabled: true,
    autoFocus: true,
    safePadding: true,
    focusable: true,
    nextFocusDown: true,
    nextFocusForward: true,
    nextFocusLeft: true,
    nextFocusRight: true,
    nextFocusUp: true,
    trapFocusLeft: true,
    trapFocusRight: true,
    trapFocusDown: true,
    trapFocusUp: true,
    scrollSnapAlign: true,
    scrollSnapOffset: true,
};

const PlatformBaseViewConfig: PartialViewConfigWithoutName = {
    bubblingEventTypes,
    directEventTypes,
    validAttributes,
};

export default PlatformBaseViewConfig;
