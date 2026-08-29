/**
 * What a control looks like when the app has said nothing.
 *
 * The other half of platform/WebOSDefaults.h. That file holds the values the RENDERER
 * needs; this one holds the values JavaScript needs, and the split is not arbitrary:
 * anything that changes LAYOUT has to be a style, because Yoga only ever sees what
 * JavaScript sends it, while anything that only changes PAINT can stay in C++. Switch's
 * track size is the first kind. A focus ring's colour is the second.
 *
 * WHERE THE VALUES COME FROM. LG's television UI is Enact, and its current theme is
 * Limestone (github.com/enactjs/limestone). Its colours are semantic tokens resolved out of
 * @enovaui/webos-tokens; these are the resolved dark-theme values, not guesses. The widgets
 * here used to carry GitHub's Primer palette, which is a fine palette that nobody chose for
 * a television.
 *
 * THE UNIT. Limestone is written in absolute pixels at UHD, so every dimension taken from
 * it is halved for the 1080p this port renders at. See WebOSDefaults.h for the long version
 * and for the device's own resolution table that settles it.
 */

export const colors = {
    // On the app's own background.
    foreground: '#ffffff',      // on-background-main
    foregroundSub: '#b3b3b3',   // on-background-sub
    error: '#ff6e42',           // on-background-default-error

    // Controls.
    surface: '#5b5d66',         // surface-default
    onSurface: '#ffffff',       // on-surface-main
    onSurfaceSub: '#b3b3b3',    // on-surface-sub

    // Focus. Limestone does not draw a ring: the control INVERTS - its surface goes white
    // and its label near-black - and lifts on a soft shadow. Sandstone did the same with
    // its own values.
    focusSurface: '#ffffff',    // surface-default-focused
    onFocusSurface: '#262626',  // on-surface-main-focused

    // A switch. The thumb is NOT white, which is easy to assume and wrong.
    toggleTrack: '#737373',       // surface-toggle
    toggleTrackActive: '#3dbf94', // surface-toggle-active
    toggleThumb: '#b3b3b3',       // surface-toggle-handle, the thumb when OFF
    toggleThumbActive: '#ffffff', // on-surface-main, the thumb when ON - not the same

    // Popups, and the surprise in the whole set: Limestone's dialogs are LIGHT on a dark
    // UI. A popup is a pale panel with near-black text, the inverse of the app behind it.
    popupBackground: '#e0e0e0',   // background-popup-default
    onPopup: '#262626',           // on-background-popup-main
    onPopupSub: '#5c5c5c',        // on-background-popup-sub
    popupSurface: '#8d909e',      // surface-popup-default
    onPopupSurface: '#262626',    // on-surface-popup-default
    scrim: '#000000',             // scrim-default
    // A Limestone Spinner sits on a plate: its `transparent` prop defaults to false, so
    // the disc is part of the control rather than an option.
    spinnerSurface: '#42444a',    // surface-spinner
};

// Limestone's radius tokens, halved from UHD: button 36, container 60, popup 108.
export const radius = {control: 18, container: 30, popup: 54};

// The shadow a focused control lifts on: 0 24px 36px at UHD, black at 0.35.
export const focusShadow = {offsetY: 12, blur: 18, color: 'rgba(0, 0, 0, 0.35)'};

export default {colors, radius, focusShadow};
