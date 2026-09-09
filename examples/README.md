# Examples

Twenty-seven apps, grouped by what they are for rather than by name. Each is a real bundle:
`npx react-native bundle --platform webos --entry-file examples/<group>/<name>/index.js
--dev false --bundle-output /tmp/b.js`, and CI bundles every one of them on every push.

| group | what it answers |
| --- | --- |
| `apps/` | whole applications - `basic` (the one the build packages), `navigation` (react-navigation), `official` (React Native's own new-app screen) |
| `focus/` | the remote. `focus` is what a focused control should *look* like; `tvapi` is how focus *moves* - `nextFocus*`, `trapFocus*`, `hasTVPreferredFocus`, `useTVEventHandler` |
| `rendering/` | what the renderer can draw: `blend`, `blur`, `border`, `clip`, `iso`, `outline` |
| `defaults/` | what a control looks like with nothing set - `bare`, `alert`, and `compare`, a side-by-side against Enact/Limestone |
| `conformance/` | `surface` walks React Native's public API and reports what works on a television; `fonts` and `modules` are the two suites that need an argument, because each asserts on something the app *ships* rather than something the platform has; `rntester` runs React Native's own gallery, and needs a checkout beside this repo |
| `text/` | `richtext` - nested `<Text>`, weights, alignment |
| `media/` | `video` - the hardware plane behind the app |

`apps/basic` is the one the build packages as `rn-example`, so it is the one that has to
keep working: `cmake --build build --target rn-example-ipk`.

`conformance/fonts` is the one example with an `assets/fonts` directory, and it is laid out
that way on purpose: that is where `npx react-native-asset` puts fonts and where iOS and
Android read them from, so the example is what a real app looks like rather than a webOS
arrangement. On a television `scripts/package-webos.js` copies it into the ipk and the
runtime finds it beside the executable; on the desktop there is no ipk, so `rn-host` has to
be told with `--fonts`.

`conformance/modules` is the other one with an argument - `--modules build-host/modules`,
after `cmake --build build-host --target rn-module-probes` - and it is pointed at three
shared objects built from one source in `probes/`. Two of the three must be REFUSED: one
whose sidecar names a React Native this runtime is not, one that tries to register itself as
`WebOSNetInfo`. What it asserts about the third is not that a module loaded but that the
method answering ran inside `probe.so`, which the module establishes with `dladdr` on its own
code.

`focus/tvapi` is written so that geometry and the focus props DISAGREE - "first" names
"third" as its `nextFocusRight`, and the row traps rightward with a reachable button just
outside it. That is deliberate: an example where the prop and the geometry agree cannot
tell a working implementation from one that ignores the prop entirely.
