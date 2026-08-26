/**
 * React DevTools settings, for webOS.
 *
 * Another module React Native only ships per platform, and one that bites in development
 * only: `setUpReactDevTools` imports it unconditionally when `__DEV__`, so without a webOS
 * version the *dev* bundle fails to resolve while the production bundle builds fine. That
 * is a confusing way to discover a missing file - the app works until the moment you try
 * to iterate on it.
 *
 * It stores what the DevTools hook wants to remember between reloads. Android and Apple
 * persist it through an optional native module; here it lives in memory for the life of
 * the process, which costs a developer their DevTools filter settings across a restart and
 * nothing else.
 */
let globalHookSettings = null;

export function setGlobalHookSettings(settings) {
    globalHookSettings = settings;
}

export function getGlobalHookSettings() {
    return globalHookSettings;
}
